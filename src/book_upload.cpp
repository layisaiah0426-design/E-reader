// book_upload.cpp — Upload your own EPUB/TXT/PDF files over local WiFi.
// The Upload screen shows a QR code of the upload URL (scan with
// the phone camera) plus the URL as text and a random 4-digit PIN
// (new every session); the web page asks for that PIN once, keeps
// it in page JS, and sends it (X-Upload-Pin header, or a pin form
// field) with every upload / delete / list request. Wrong PIN =
// clear 403 error and nothing is written or deleted. The page
// supports drag-and-drop (multiple files, sequential, with
// progress) and a plain form fallback.
// See book_upload.h for behaviour, security and EPUB notes.
//
// All device-screen drawing goes through Ui:: — no display.* /
// GxEPD2 calls. The web page is plain HTML served by the ESP32
// Arduino core WebServer; uploads stream chunk-by-chunk to SD.

#include "book_upload.h"

#include <DNSServer.h>
#include <FS.h>
#include <SD.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>
#include "qr_code.h"  // vendored ricmoo/QRCode (MIT, see header)
#include <cstring>
#include <vector>

#include "backup.h"
#include "book_cover.h"
#include "config.h"
#include "cover_logic.h"
#include "store.h"
#include "ui.h"
#include "wifi_setup.h"

namespace eink {
namespace {

// ---------------------------------------------------------------- constants
const uint16_t kWebPort = 80;
const uint16_t kDnsPort = 53;
const char kTmpPath[] = "/books/.upload.tmp";  // ignored by Reader scan
const uint32_t kMaxUploadBytes = 64UL * 1024UL * 1024UL;  // 64 MB cap

// Exit button rect (shared by draw + tap).
const int16_t kExitX = 12;
const int16_t kExitW = Ui::W - 24;
const int16_t kExitH = 60;
int16_t exitY() { return (int16_t)(Ui::H - Ui::NAV_BAR_H - kExitH - 16); }

// ---------------------------------------------------------------- state
WebServer server(kWebPort);
DNSServer dnsServer;
bool g_active = false;        // Upload screen session in progress
bool g_serving = false;       // web server is up
bool g_usingAp = false;       // we started the EINK-UPLOAD AP
bool g_sdReady = false;
bool g_routesRegistered = false;
bool g_changed = false;       // upload/delete since last loop() report
int g_uploadedCount = 0;      // this session
String g_pin;                 // random 4-digit PIN, new each session
int g_pinFailCount = 0;       // wrong-PIN attempts (rate limit)
uint32_t g_pinLockUntilMs = 0;  // PIN checks locked until this millis()
String g_lastResult;          // e.g. "Added: book.txt (12 KB)"
String g_error;               // begin() failure shown on screen

// In-flight upload (one file at a time; WebServer is single-client).
File g_uploadFile;
bool g_uploadOpen = false;
bool g_uploadRejected = false;
bool g_uploadPinBad = false;  // rejected for PIN: answer 403
String g_uploadName;          // sanitised final filename
String g_uploadError;
uint32_t g_uploadBytes = 0;

// ---------------------------------------------------------------- helpers
String htmlEscape(const String &s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

bool endsWithIgnoreCase(const String &s, const char *suffix) {
  int n = (int)strlen(suffix);
  if ((int)s.length() < n) return false;
  String tail = s.substring(s.length() - n);
  tail.toLowerCase();
  return tail == suffix;
}

// Sanitise an uploaded filename: basename only (no path traversal),
// .epub/.txt/.pdf only, unsafe characters replaced, length capped.
// Returns "" if the extension is not allowed.
String sanitizeBookFilename(const String &raw) {
  String name = raw;
  int slash = name.lastIndexOf('/');
  int backslash = name.lastIndexOf('\\');
  int cut = slash > backslash ? slash : backslash;
  if (cut >= 0) name = name.substring(cut + 1);
  name.trim();

  String ext;
  if (endsWithIgnoreCase(name, ".epub")) ext = ".epub";
  else if (endsWithIgnoreCase(name, ".txt")) ext = ".txt";
  else if (endsWithIgnoreCase(name, ".pdf")) ext = ".pdf";
  else return "";

  String stem = name.substring(0, name.length() - ext.length());
  String clean;
  for (size_t i = 0; i < stem.length(); i++) {
    char c = stem[i];
    if ((uint8_t)c < 0x20 || c == '/' || c == '\\' || c == ':' ||
        c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
        c == '|') {
      clean += '-';
    } else {
      clean += c;
    }
  }
  // No leading dots/spaces (hidden files, "." / ".."), no trailing
  // dots/spaces (FAT-hostile).
  while (clean.length() > 0 && (clean[0] == '.' || clean[0] == ' '))
    clean = clean.substring(1);
  while (clean.length() > 0 &&
         (clean[clean.length() - 1] == '.' ||
          clean[clean.length() - 1] == ' '))
    clean = clean.substring(0, clean.length() - 1);
  if (clean.length() == 0) clean = "book";
  if (clean.length() > 72) clean = clean.substring(0, 72);
  return clean + ext;
}

// "name.ext" -> "name.ext", or "name-1.ext", "name-2.ext", ... if
// that name is already on the card. Never overwrites a book.
String uniqueBookFilename(const String &name) {
  String path = String(BOOKS_DIR) + "/" + name;
  if (!SD.exists(path)) return name;
  int dot = name.lastIndexOf('.');
  String stem = dot > 0 ? name.substring(0, dot) : name;
  String ext = dot > 0 ? name.substring(dot) : "";
  for (int i = 1; i < 1000; i++) {
    String candidate = stem + "-" + String(i) + ext;
    if (!SD.exists(String(BOOKS_DIR) + "/" + candidate)) return candidate;
  }
  return name;  // give up after 999; rename below will fail honestly
}

String formatSize(uint32_t bytes) {
  if (bytes < 1024) return String(bytes) + " B";
  if (bytes < 1024UL * 1024UL)
    return String((bytes + 512) / 1024) + " KB";
  return String(bytes / (1024.0f * 1024.0f), 1) + " MB";
}

// ---------------------------------------------------------------- PIN
// The PIN is shown only on the device screen. The web page sends it
// as the X-Upload-Pin header (JS) or a "pin" form field (plain
// form / delete buttons / ?pin= list). For multipart uploads the
// pin field must come BEFORE the file field: WebServer parses
// parts in order, so server.arg("pin") is already set when
// UPLOAD_FILE_START fires and a wrong PIN never opens a file.
String suppliedPin() {
  if (server.hasHeader("X-Upload-Pin")) return server.header("X-Upload-Pin");
  return server.arg("pin");
}

// Constant-time compare against the session PIN (both 4 chars).
bool pinMatches(const String &supplied) {
  if (g_pin.length() != 4 || supplied.length() != 4) return false;
  uint8_t diff = 0;
  for (int i = 0; i < 4; i++) diff |= (uint8_t)(supplied[i] ^ g_pin[i]);
  return diff == 0;
}

// True if this request may upload/delete/list. On false, err says
// why (wrong PIN, or rate-limit lockout after 10 wrong tries:
// PIN checks pause for 30 s, then work again — the PIN itself does
// not change, so Isaiah just waits and retypes it).
bool checkPin(String &err) {
  uint32_t now = millis();
  if (g_pinLockUntilMs != 0 && (int32_t)(now - g_pinLockUntilMs) < 0) {
    err = "Too many wrong PINs. Wait " +
          String((g_pinLockUntilMs - now + 999) / 1000) +
          " seconds, then enter the PIN shown on the device.";
    return false;
  }
  if (pinMatches(suppliedPin())) {
    g_pinFailCount = 0;
    return true;
  }
  if (++g_pinFailCount >= 10) {
    g_pinFailCount = 0;
    g_pinLockUntilMs = now + 30000;
    err = "Too many wrong PINs. Wait 30 seconds, then enter the "
          "PIN shown on the device.";
  } else {
    err = "Wrong PIN. Enter the 4-digit PIN shown on the device's "
          "Upload books screen.";
  }
  Serial.println("[book-upload] PIN rejected");
  return false;
}

struct CardBook {
  String name;
  uint32_t size = 0;
  bool hasCover = false;
};

// Books currently in /books (same .epub/.txt/.pdf filter as the Reader).
std::vector<CardBook> listCardBooks() {
  std::vector<CardBook> books;
  if (!g_sdReady) return books;
  File dir = SD.open(BOOKS_DIR);
  if (!dir) return books;
  while (true) {
    File entry = dir.openNextFile();
    if (!entry) break;
    String name = entry.name();
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    bool isBook = !entry.isDirectory() &&
                  (endsWithIgnoreCase(name, ".epub") ||
                   endsWithIgnoreCase(name, ".txt") ||
                   endsWithIgnoreCase(name, ".pdf"));
    uint32_t size = isBook ? (uint32_t)entry.size() : 0;
    entry.close();
    if (isBook) {
      CardBook book;
      book.name = name;
      book.size = size;
      book.hasCover = coverExists(name);
      books.push_back(book);
    }
  }
  dir.close();
  // Simple sort by name (book counts are small).
  for (size_t i = 0; i < books.size(); i++) {
    for (size_t j = i + 1; j < books.size(); j++) {
      String a = books[i].name; a.toLowerCase();
      String b = books[j].name; b.toLowerCase();
      if (b < a) {
        CardBook tmp = books[i];
        books[i] = books[j];
        books[j] = tmp;
      }
    }
  }
  return books;
}

// ---------------------------------------------------------------- web page
String pageHead(const String &title) {
  String h;
  h += "<!DOCTYPE html><html><head><meta charset=\"utf-8\">";
  h += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">";
  h += "<title>" + htmlEscape(title) + "</title>";
  h += "<style>body{font-family:sans-serif;max-width:520px;margin:1em auto;"
       "padding:0 1em;line-height:1.4}button{padding:.7em 1.5em;font-size:1em}"
       "input[type=file]{margin:.5em 0}.status{color:#555;font-size:.9em}"
       "#pin{font-size:1.6em;letter-spacing:.4em;width:5em;text-align:center}"
       ".err{color:#b00;font-weight:bold}.ok{color:#070;font-weight:bold}"
       "li{margin:.4em 0}form.del{display:inline}form.del button{padding:.2em .7em;"
       "font-size:.9em}"
       "#drop{border:3px dashed #888;border-radius:12px;padding:2em 1em;"
       "text-align:center;cursor:pointer;margin:1em 0}"
       "#drop.over{border-color:#000;background:#eee}"
       "#queue li{list-style:none;margin:.6em 0}progress{width:100%}"
       ".coverrow{display:flex;gap:.8em;align-items:flex-start}"
       "canvas.cover{width:90px;height:135px;border:1px solid #888;"
       "background:#eee;flex:none}.coverctl{font-size:.9em}"
       "</style></head><body>\n";
  h += "<p class=\"status\">Device: E-ink Display &mdash; LILYGO T5 S3 Pro Lite</p>\n";
  return h;
}

// Books-on-card list fragment. Served inside the full page (after
// a correct ?pin=) and on its own from GET /list (PIN header), so
// the JS page can refresh it without reloading or re-typing the
// PIN. pinForForms fills the delete forms' hidden pin field for
// the no-JS path; JS sends the header instead.
String bookListHtml(const String &pinForForms) {
  std::vector<CardBook> books = listCardBooks();
  String page;
  page += "<h2>Books on the card (" + String((int)books.size()) + ")</h2>\n";
  if (books.empty()) {
    page += "<p><i>No books yet.</i></p>\n";
  } else {
    page += "<ul>\n";
    for (const auto &b : books) {
      page += "<li><div class=\"coverrow\">";
      // Cover preview: JS fetches the raw cover (PIN header) and
      // paints it; empty grey box = initials placeholder on device.
      page += "<canvas class=\"cover\" width=\"180\" height=\"270\" "
              "data-cover-book=\"" + htmlEscape(b.name) + "\"></canvas>";
      page += "<div>" + htmlEscape(b.name) + " (" + formatSize(b.size) + ")<br>";
      page += "<span class=\"coverctl\">Cover: " +
              String(b.hasCover ? "picture set" : "placeholder") + "<br>";
      page += "<label>Choose cover picture "
              "<input type=\"file\" accept=\"image/*\" class=\"coverpick\" "
              "data-book=\"" + htmlEscape(b.name) + "\"></label><br>";
      if (b.hasCover) {
        page += "<button type=\"button\" class=\"coverremove\" data-book=\"" +
                htmlEscape(b.name) + "\">Remove cover</button> ";
      }
      page += "<span class=\"status coverstatus\"></span></span><br>";
      page += "<form class=\"del\" method=\"POST\" action=\"/delete\" "
              "data-name=\"" + htmlEscape(b.name) + "\" "
              "onsubmit=\"return confirm('Delete this book from the card?')\">";
      page += "<input type=\"hidden\" name=\"pin\" value=\"" +
              htmlEscape(pinForForms) + "\">";
      page += "<input type=\"hidden\" name=\"name\" value=\"" +
              htmlEscape(b.name) + "\">";
      page += "<button type=\"submit\">Delete</button></form></div></div></li>\n";
    }
    page += "</ul>\n";
  }
  return page;
}

// The upload page. includeList=false is the locked shell anyone on
// the WiFi sees first: upload controls + PIN entry, but no book
// names. Entering the PIN (JS: kept in a page variable, sent as
// the X-Upload-Pin header; no-JS: GET /?pin=....) unlocks the
// list, uploads and deletes for this session.
String uploadFormAndList(bool includeList, const String &pinForForms,
                         const String &pinError) {
  String page;
  page += "<h2>Enter the PIN</h2>\n";
  page += "<p>The device's Upload books screen shows a 4-digit "
          "PIN (new every time). Type it here once — uploads, the "
          "book list and deletes all need it.</p>\n";
  if (pinError.length() > 0)
    page += "<p class=\"err\">" + htmlEscape(pinError) + "</p>\n";
  page += "<form id=\"unlock\" method=\"GET\" action=\"/\">\n";
  page += "<input id=\"pin\" name=\"pin\" inputmode=\"numeric\" "
          "pattern=\"[0-9]*\" maxlength=\"4\" autocomplete=\"off\" "
          "value=\"" + htmlEscape(pinForForms) + "\" "
          "placeholder=\"PIN\"> ";
  page += "<button type=\"submit\">Unlock</button> ";
  page += "<span id=\"pinstatus\" class=\"status\">" +
          String(includeList ? "Unlocked." : "") + "</span>\n</form>\n";

  page += "<h2>Upload books</h2>\n";
  page += "<p>Drop your own <b>.epub</b>, <b>.txt</b> or <b>.pdf</b> "
          "files below, or tap to choose them. Several files at once "
          "is fine — they upload one after another. Each is saved to "
          "the TF card (<code>/books</code>) and shows up in the "
          "Reader when you exit the Upload screen on the device. A "
          "name that already exists is kept as <code>name-1</code>, "
          "<code>name-2</code>, etc.</p>\n";
  // Drag-and-drop zone + picker (JS). The plain form under it is
  // the no-JS fallback (one file at a time); its pin field must
  // come before the file field (see checkPin).
  page += "<div id=\"drop\">Drop book files here<br>"
          "<span class=\"status\">or tap to choose (.epub / .txt / .pdf)"
          "</span></div>\n";
  page += "<ul id=\"queue\"></ul>\n";
  page += "<p id=\"done\" class=\"ok\" hidden>All done.</p>\n";
  page += "<form id=\"plain\" method=\"POST\" action=\"/upload\" "
          "enctype=\"multipart/form-data\">\n";
  page += "<input type=\"hidden\" name=\"pin\" id=\"plainpin\" value=\"" +
          htmlEscape(pinForForms) + "\">\n";
  page += "<input id=\"picker\" type=\"file\" name=\"book\" "
          "accept=\".epub,.txt,.pdf\" multiple required><br>\n";
  page += "<button type=\"submit\">Upload</button>\n</form>\n";
  page += "<p><label><b>Optional cover picture</b> for the next "
          "book you upload: <input id=\"newcover\" type=\"file\" "
          "accept=\"image/*\"></label><br>"
          "<span class=\"status\">Any picture works — it is "
          "centre-cropped to a book cover and shown in grey on "
          "the device. You can also set/change a cover per book "
          "in the list below.</span></p>\n";
  page += "<p class=\"status\">EPUB, TXT and PDF all open in the "
          "Reader. PDFs are read as extracted text: scanned / "
          "image-only PDFs have no text to extract.</p>\n";
  page += "<h2>Backup &amp; restore</h2>\n";
  page += "<p>Download a backup ZIP of your library, shelves, "
          "bookmarks, highlights, reading progress, settings, "
          "flashcards, habits and saved words. Book files are "
          "only included if you tick the box.</p>\n";
  page += "<p><label><input type=\"checkbox\" id=\"backupbooks\"> "
          "Include books + covers</label><br>";
  page += "<button type=\"button\" id=\"backupdl\">Download backup</button> ";
  page += "<span id=\"backupstatus\" class=\"status\"></span></p>\n";
  page += "<form method=\"GET\" action=\"/backup\">"
          "<input type=\"hidden\" name=\"pin\" class=\"pinsync\" value=\"" +
          htmlEscape(pinForForms) + "\">"
          "<label><input type=\"checkbox\" name=\"books\" value=\"1\"> "
          "Include books + covers (no-JS)</label> "
          "<button type=\"submit\">Download</button></form>\n";
  page += "<p>Restore replaces library/settings/progress on the "
          "device with the backup's. You will see a summary and "
          "confirm before anything is applied.</p>\n";
  page += "<form method=\"POST\" action=\"/restore\" "
          "enctype=\"multipart/form-data\">\n";
  page += "<input type=\"hidden\" name=\"pin\" class=\"pinsync\" value=\"" +
          htmlEscape(pinForForms) + "\">\n";
  page += "<input type=\"file\" name=\"backup\" accept=\".zip\" required> "
          "<button type=\"submit\">Upload backup to restore</button>"
          "</form>\n";
  page += "<div id=\"booklist\">\n";
  if (includeList) {
    page += bookListHtml(pinForForms);
  } else {
    page += "<h2>Books on the card</h2>\n"
            "<p><i>Enter the PIN above to see them.</i></p>\n";
  }
  page += "</div>\n";
  page += R"JS(<script>
(function(){
var drop=document.getElementById('drop'),picker=document.getElementById('picker'),
queue=document.getElementById('queue'),done=document.getElementById('done'),
form=document.getElementById('plain'),pinInput=document.getElementById('pin'),
pinStatus=document.getElementById('pinstatus'),booklist=document.getElementById('booklist'),
plainPin=document.getElementById('plainpin'),unlock=document.getElementById('unlock'),
pin=pinInput.value||'',files=[],busy=false,
newCover=document.getElementById('newcover');
function okName(n){return /\.(epub|txt|pdf)$/i.test(n);}
function setPin(v){pin=v;plainPin.value=v;
  var sync=document.querySelectorAll('input.pinsync');
  for(var i=0;i<sync.length;i++)sync[i].value=v;}
var backupDl=document.getElementById('backupdl'),
backupBooks=document.getElementById('backupbooks'),
backupStatus=document.getElementById('backupstatus');
if(backupDl)backupDl.addEventListener('click',function(){
  if(pin.length!==4){backupStatus.textContent='Enter the PIN first.';
    backupStatus.className='err';return;}
  backupStatus.textContent='preparing backup...';backupStatus.className='status';
  fetch('/backup?books='+(backupBooks.checked?'1':'0'),
        {headers:{'X-Upload-Pin':pin}})
  .then(function(r){if(!r.ok)return r.text().then(function(t){throw new Error(t);});
    return r.blob();})
  .then(function(blob){
    var a=document.createElement('a');
    a.href=URL.createObjectURL(blob);a.download='eink-backup.zip';
    document.body.appendChild(a);a.click();a.remove();
    backupStatus.textContent='Backup downloaded.';backupStatus.className='ok';})
  .catch(function(e){backupStatus.textContent='Backup failed: '+e.message;
    backupStatus.className='err';});
});
function wireDeletes(){
  var forms=booklist.querySelectorAll('form.del');
  for(var i=0;i<forms.length;i++)(function(f){
    f.removeAttribute('onsubmit');
    f.addEventListener('submit',function(e){
      e.preventDefault();
      if(!confirm('Delete this book from the card?'))return;
      var body=new URLSearchParams();body.append('name',f.getAttribute('data-name'));
      fetch('/delete',{method:'POST',headers:{'X-Upload-Pin':pin,'X-Upload-Ajax':'1'},body:body})
      .then(function(r){return r.text().then(function(t){
        pinStatus.textContent=r.ok?t:('Delete failed: '+t);
        pinStatus.className=r.ok?'ok':'err';refreshList();});})
      .catch(function(){pinStatus.textContent='Delete failed (connection).';pinStatus.className='err';});
    });
  })(forms[i]);
}

// Cover pictures: browser centre-crops the chosen image to
// 180x270, converts to 16 greys with Floyd-Steinberg dithering,
// packs 4bpp (high nibble = left pixel) exactly matching
// src/cover_logic.h, and POSTs the 24300 raw bytes.
function imageToCoverRaw(file){
  return new Promise(function(resolve,reject){
    var url=URL.createObjectURL(file),img=new Image();
    img.onload=function(){
      URL.revokeObjectURL(url);
      var W=180,H=270,cv=document.createElement('canvas');
      cv.width=W;cv.height=H;
      var ctx=cv.getContext('2d');
      var scale=Math.max(W/img.naturalWidth,H/img.naturalHeight);
      var dw=img.naturalWidth*scale,dh=img.naturalHeight*scale;
      ctx.fillStyle='#fff';ctx.fillRect(0,0,W,H);
      ctx.drawImage(img,(W-dw)/2,(H-dh)/2,dw,dh);
      var px=ctx.getImageData(0,0,W,H).data;
      var work=new Float32Array(W*H);
      for(var i=0;i<W*H;i++)
        work[i]=(299*px[i*4]+587*px[i*4+1]+114*px[i*4+2]+500)/1000;
      var raw=new Uint8Array(W*H/2);
      for(var y=0;y<H;y++)for(var x=0;x<W;x++){
        var idx=y*W+x,old=work[idx];
        var grey=Math.max(0,Math.min(15,Math.round(old*15/255)));
        if(idx%2===0)raw[idx/2]=(grey<<4);
        else raw[idx/2]|=grey;
        var err=old-grey*255/15;
        if(x+1<W)work[idx+1]+=err*7/16;
        if(y+1<H){
          if(x>0)work[idx+W-1]+=err*3/16;
          work[idx+W]+=err*5/16;
          if(x+1<W)work[idx+W+1]+=err/16;
        }
      }
      resolve(raw);
    };
    img.onerror=function(){URL.revokeObjectURL(url);reject(new Error('image'));};
    img.src=url;
  });
}
function postCover(book,file){
  return imageToCoverRaw(file).then(function(raw){
    // Multipart (pin + book fields before the file) so the
    // device can check the PIN before opening any file; the
    // file part is exactly the 24300 raw cover bytes.
    var fd=new FormData();
    fd.append('pin',pin);fd.append('book',book);
    fd.append('cover',new Blob([raw],{type:'application/octet-stream'}),
              'cover.raw');
    return fetch('/cover',{method:'POST',
      headers:{'X-Upload-Pin':pin},body:fd});
  }).then(function(r){return r.text().then(function(t){
    if(!r.ok)throw new Error(t);return t;});});
}
function paintCover(canvas){
  var book=canvas.getAttribute('data-cover-book');
  fetch('/cover?book='+encodeURIComponent(book),{headers:{'X-Upload-Pin':pin}})
  .then(function(r){if(!r.ok)throw new Error('none');return r.arrayBuffer();})
  .then(function(buf){
    var raw=new Uint8Array(buf);if(raw.length!==24300)return;
    var ctx=canvas.getContext('2d');
    var img=ctx.createImageData(180,270);
    for(var i=0;i<180*270;i++){
      var packed=raw[Math.floor(i/2)];
      var grey=(i%2===0)?(packed>>4):(packed&15);
      var v=grey*255/15;
      img.data[i*4]=v;img.data[i*4+1]=v;img.data[i*4+2]=v;img.data[i*4+3]=255;
    }
    ctx.putImageData(img,0,0);
  }).catch(function(){});
}
function wireCovers(){
  var canvases=booklist.querySelectorAll('canvas.cover');
  for(var i=0;i<canvases.length;i++)paintCover(canvases[i]);
  var picks=booklist.querySelectorAll('input.coverpick');
  for(var j=0;j<picks.length;j++)(function(input){
    input.addEventListener('change',function(){
      if(!input.files.length)return;
      var st=input.closest('li').querySelector('.coverstatus');
      st.textContent='setting cover...';
      postCover(input.getAttribute('data-book'),input.files[0])
      .then(function(t){st.textContent=t;refreshList();})
      .catch(function(e){st.textContent='Cover failed: '+e.message;});
    });
  })(picks[j]);
  var removes=booklist.querySelectorAll('button.coverremove');
  for(var k=0;k<removes.length;k++)(function(btn){
    btn.addEventListener('click',function(){
      if(!confirm('Remove this cover picture?'))return;
      var body=new URLSearchParams();
      body.append('book',btn.getAttribute('data-book'));
      fetch('/cover-remove',{method:'POST',
        headers:{'X-Upload-Pin':pin},body:body})
      .then(function(r){return r.text().then(function(t){
        pinStatus.textContent=t;pinStatus.className=r.ok?'ok':'err';
        refreshList();});})
      .catch(function(){pinStatus.textContent='Remove failed (connection).';
        pinStatus.className='err';});
    });
  })(removes[k]);
}
function refreshList(){
  if(pin.length!==4)return;
  fetch('/list',{headers:{'X-Upload-Pin':pin}})
  .then(function(r){return r.text().then(function(t){
    if(r.ok){booklist.innerHTML=t;wireDeletes();wireCovers();
      pinStatus.textContent='Unlocked.';pinStatus.className='ok';}
    else{pinStatus.textContent=t;pinStatus.className='err';}
  });})
  .catch(function(){pinStatus.textContent='Could not reach the device.';pinStatus.className='err';});
}
pinInput.addEventListener('input',function(){
  setPin(pinInput.value.replace(/[^0-9]/g,''));
  if(pin.length===4)refreshList();
  else{pinStatus.textContent='';pinStatus.className='status';}
});
unlock.addEventListener('submit',function(e){
  e.preventDefault();setPin(pinInput.value.replace(/[^0-9]/g,''));
  if(pin.length===4)refreshList();
  else{pinStatus.textContent='Enter the 4-digit PIN from the device screen.';pinStatus.className='err';}
});
function enqueue(list){
  if(pin.length!==4){
    pinStatus.textContent='Enter the 4-digit PIN from the device screen first.';
    pinStatus.className='err';pinInput.focus();return;
  }
  for(var i=0;i<list.length;i++){
    var f=list[i],li=document.createElement('li');
    if(!okName(f.name)){li.innerHTML='<span class="err">Skipped (only .epub/.txt/.pdf): </span>';li.appendChild(document.createTextNode(f.name));queue.appendChild(li);continue;}
    li.appendChild(document.createTextNode(f.name+' '));
    var bar=document.createElement('progress');bar.max=100;bar.value=0;
    var st=document.createElement('span');st.className='status';st.textContent='waiting';
    li.appendChild(bar);li.appendChild(st);queue.appendChild(li);
    files.push({file:f,bar:bar,st:st});
  }
  done.hidden=true;next();
}
function next(){
  if(busy)return;
  var item=files.shift();
  if(!item){done.hidden=false;refreshList();return;}
  busy=true;item.st.textContent='uploading...';
  var fd=new FormData();fd.append('pin',pin);fd.append('book',item.file,item.file.name);
  var xhr=new XMLHttpRequest();
  xhr.open('POST','/upload');
  xhr.setRequestHeader('X-Upload-Ajax','1');
  xhr.setRequestHeader('X-Upload-Pin',pin);
  xhr.upload.onprogress=function(e){if(e.lengthComputable)item.bar.value=Math.round(e.loaded*100/e.total);};
  xhr.onload=function(){
    busy=false;
    if(xhr.status>=200&&xhr.status<300){
      item.bar.value=100;
      item.st.innerHTML='<span class="ok">done</span> '+xhr.responseText;
      // Optional cover picture chosen above applies to this
      // (the next) uploaded book, then clears.
      if(newCover&&newCover.files.length){
        var finalName=xhr.responseText.replace(/ \([0-9.]+ [A-Z]+\)$/,'');
        var coverFile=newCover.files[0];newCover.value='';
        item.st.innerHTML+=' <span class="status">setting cover...</span>';
        postCover(finalName,coverFile)
        .then(function(t){item.st.innerHTML+=' <span class="ok">'+t+'</span>';next();})
        .catch(function(e){
          item.st.innerHTML+=' <span class="err">cover failed: '+e.message+'</span>';
          next();});
        return;
      }
    }
    else{item.st.innerHTML='<span class="err">failed</span> '+xhr.responseText;}
    next();
  };
  xhr.onerror=function(){busy=false;item.st.innerHTML='<span class="err">failed (connection)</span>';next();};
  xhr.send(fd);
}
drop.addEventListener('click',function(){picker.click();});
['dragenter','dragover'].forEach(function(ev){drop.addEventListener(ev,function(e){e.preventDefault();drop.classList.add('over');});});
['dragleave','drop'].forEach(function(ev){drop.addEventListener(ev,function(e){e.preventDefault();drop.classList.remove('over');});});
drop.addEventListener('drop',function(e){enqueue(e.dataTransfer.files);});
picker.addEventListener('change',function(){enqueue(picker.files);picker.value='';});
form.addEventListener('submit',function(e){e.preventDefault();enqueue(picker.files);});
wireDeletes();wireCovers();
})();
</script>
)JS";

  page += "<p class=\"status\">This page only works while the Upload "
          "screen is open on the device. Exit that screen when done.</p>\n";
  page += "</body></html>\n";
  return page;
}

void handleRoot() {
  String page = pageHead("E-ink Display — Upload Books");
  page += "<h1>Upload Books</h1>\n";
  if (!server.hasArg("pin")) {
    // Locked shell: no book names until the PIN is entered.
    page += uploadFormAndList(false, "", "");
    server.send(200, "text/html", page);
    return;
  }
  String err;
  if (checkPin(err)) {
    page += uploadFormAndList(true, suppliedPin(), "");
    server.send(200, "text/html", page);
  } else {
    page += uploadFormAndList(false, "", err);
    server.send(403, "text/html", page);
  }
}

// GET /list — book list fragment, PIN required (header or ?pin=).
void handleList() {
  String err;
  if (!checkPin(err)) {
    server.send(403, "text/plain", err);
    return;
  }
  server.send(200, "text/html", bookListHtml(""));
}

void closeUploadFile(bool removeTmp) {
  if (g_uploadOpen) {
    g_uploadFile.close();
    g_uploadOpen = false;
  }
  if (removeTmp && g_sdReady) SD.remove(kTmpPath);
}

// Multipart file handler: called for each chunk of the upload.
// Streams straight to the temp file on SD — the book is never
// loaded into RAM.
void handleUploadFile() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    g_uploadRejected = false;
    g_uploadPinBad = false;
    g_uploadError = "";
    g_uploadBytes = 0;
    g_uploadName = sanitizeBookFilename(upload.filename);
    String pinErr;
    if (!checkPin(pinErr)) {
      // Wrong/missing PIN: no temp file is opened, chunks are
      // discarded, and handleUploadDone answers 403.
      g_uploadRejected = true;
      g_uploadPinBad = true;
      g_uploadError = pinErr;
    } else if (!g_sdReady) {
      g_uploadRejected = true;
      g_uploadError = "No SD card in the device.";
    } else if (g_uploadName.length() == 0) {
      g_uploadRejected = true;
      g_uploadError = "Only .epub, .txt and .pdf files are accepted.";
    } else {
      SD.mkdir(BOOKS_DIR);
      SD.remove(kTmpPath);  // stale temp from an aborted upload
      g_uploadFile = SD.open(kTmpPath, FILE_WRITE);
      g_uploadOpen = (bool)g_uploadFile;
      if (!g_uploadOpen) {
        g_uploadRejected = true;
        g_uploadError = "Could not open the SD card for writing.";
      }
    }
    Serial.print("[book-upload] start: ");
    Serial.println(upload.filename);
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (g_uploadRejected || !g_uploadOpen) return;  // discard chunks
    g_uploadBytes += upload.currentSize;
    if (g_uploadBytes > kMaxUploadBytes) {
      g_uploadRejected = true;
      g_uploadError = "File is larger than 64 MB.";
      closeUploadFile(true);
      return;
    }
    size_t written = g_uploadFile.write(upload.buf, upload.currentSize);
    if (written != upload.currentSize) {
      g_uploadRejected = true;
      g_uploadError = "SD card write failed (card full?).";
      closeUploadFile(true);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (g_uploadOpen) {
      g_uploadFile.close();
      g_uploadOpen = false;
    }
    Serial.print("[book-upload] end: ");
    Serial.print(g_uploadBytes);
    Serial.println(" bytes");
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    g_uploadRejected = true;
    g_uploadError = "Upload was interrupted.";
    closeUploadFile(true);
    Serial.println("[book-upload] aborted");
  }
}

// Runs after the multipart body is fully received: move the temp
// file into /books under its final (unique) name and report.
void handleUploadDone() {
  String page = pageHead("Upload — E-ink Display");
  bool ok = false;
  String finalName;
  if (g_uploadRejected) {
    closeUploadFile(true);
  } else if (g_uploadBytes == 0) {
    g_uploadError = "That file was empty.";
    closeUploadFile(true);
  } else {
    finalName = uniqueBookFilename(g_uploadName);
    String finalPath = String(BOOKS_DIR) + "/" + finalName;
    ok = SD.rename(kTmpPath, finalPath);
    if (!ok) {
      g_uploadError = "Could not save the book to the SD card.";
      SD.remove(kTmpPath);
    }
  }

  if (ok) {
    g_uploadedCount++;
    g_changed = true;
    g_lastResult = "Added: " + finalName + " (" +
                   formatSize(g_uploadBytes) + ")";
    page += "<h1>Uploaded</h1>\n";
    page += "<p class=\"ok\">" + htmlEscape(finalName) + " (" +
            formatSize(g_uploadBytes) + ") is on the card.</p>\n";
    page += "<p>Exit the Upload screen on the device and it will be "
            "in the Reader list. Upload another below if you like.</p>\n";
    Serial.print("[book-upload] saved ");
    Serial.println(finalName);
  } else {
    if (g_uploadError.length() == 0)
      g_uploadError = "Upload failed — please try again.";
    g_lastResult = "Upload failed: " + g_uploadError;
    g_changed = true;
    page += "<h1>Upload failed</h1>\n";
    page += "<p class=\"err\">" + htmlEscape(g_uploadError) + "</p>\n";
    Serial.print("[book-upload] failed: ");
    Serial.println(g_uploadError);
  }
  int status = ok ? 200 : (g_uploadPinBad ? 403 : 400);
  if (server.hasHeader("X-Upload-Ajax")) {
    // Drag-and-drop queue: short status, no full page.
    server.send(status, "text/plain",
                ok ? finalName + " (" + formatSize(g_uploadBytes) + ")"
                   : g_uploadError);
    return;
  }
  page += uploadFormAndList(!g_uploadPinBad,
                            g_uploadPinBad ? "" : suppliedPin(),
                            g_uploadPinBad ? g_uploadError : "");
  server.send(status, "text/html", page);
}

void handleDelete() {
  String pinErr;
  if (!checkPin(pinErr)) {
    // Wrong/missing PIN: nothing is deleted.
    if (server.hasHeader("X-Upload-Ajax")) {
      server.send(403, "text/plain", pinErr);
      return;
    }
    String page = pageHead("Delete — E-ink Display");
    page += "<h1>Delete failed</h1>\n";
    page += "<p class=\"err\">" + htmlEscape(pinErr) + "</p>\n";
    page += uploadFormAndList(false, "", pinErr);
    server.send(403, "text/html", page);
    return;
  }
  // Same sanitising as upload: basename only, .epub/.txt/.pdf only, so
  // this can only ever remove a book inside /books.
  String name = sanitizeBookFilename(server.arg("name"));
  String page = pageHead("Delete — E-ink Display");
  bool ok = false;
  if (g_sdReady && name.length() > 0) {
    ok = SD.remove(String(BOOKS_DIR) + "/" + name);
    if (ok) coverDeleteFiles(name);
    if (ok && endsWithIgnoreCase(name, ".pdf")) {
      // Drop the extracted-text cache sidecar too (see reader.cpp).
      String stem = name.substring(0, name.length() - 4);
      SD.remove(String(BOOKS_DIR) + "/.cache/" + stem + ".txt");
    }
  }
  if (ok) {
    g_changed = true;
    g_lastResult = "Deleted: " + name;
    page += "<h1>Deleted</h1>\n";
    page += "<p class=\"ok\">" + htmlEscape(name) +
            " was removed from the card.</p>\n";
    Serial.print("[book-upload] deleted ");
    Serial.println(name);
  } else {
    page += "<h1>Delete failed</h1>\n";
    page += "<p class=\"err\">That book could not be deleted "
            "(already gone?).</p>\n";
  }
  if (server.hasHeader("X-Upload-Ajax")) {
    server.send(ok ? 200 : 400, "text/plain",
                ok ? "Deleted: " + name
                   : "That book could not be deleted (already gone?).");
    return;
  }
  page += uploadFormAndList(true, suppliedPin(), "");
  server.send(ok ? 200 : 400, "text/html", page);
}


// ---------------------------------------------------------------- covers
// Cover picture for one book on the card. Book name goes through
// the same sanitising as upload/delete and must exist in /books,
// so these endpoints can only touch that book's cover file.
String coverBookArg() {
  String name = sanitizeBookFilename(server.arg("book"));
  if (name.length() == 0 || !g_sdReady) return "";
  if (!SD.exists(String(BOOKS_DIR) + "/" + name)) return "";
  return name;
}

// GET /cover?book=<name> — raw 180x270 4bpp cover bytes for the
// page preview. PIN required. 404 = placeholder on the device.
void handleCoverGet() {
  String err;
  if (!checkPin(err)) {
    server.send(403, "text/plain", err);
    return;
  }
  String name = coverBookArg();
  if (name.length() == 0 || !coverExists(name)) {
    server.send(404, "text/plain", "No cover picture for that book.");
    return;
  }
  File f = SD.open(coverPathForBook(name), FILE_READ);
  if (!f) {
    server.send(404, "text/plain", "No cover picture for that book.");
    return;
  }
  String raw;
  raw.reserve(coverfeat::kCoverBytes);
  uint8_t buf[1024];
  while (f.available()) {
    int n = f.read(buf, sizeof(buf));
    if (n <= 0) break;
    raw.concat(buf, (unsigned int)n);
  }
  f.close();
  server.send(200, "application/octet-stream", raw);
}

// POST /cover — multipart from the page JS: pin + book fields,
// then the cover file part holding exactly
// coverfeat::kCoverBytes raw bytes. (Multipart, not a raw body:
// Arduino core 2.0.14's WebServer has no raw handler.) Streamed
// to a temp file, size-validated, then renamed over the book's
// cover. Wrong PIN writes nothing.
File g_coverFile;
bool g_coverOpen = false;
bool g_coverRejected = false;
bool g_coverPinBad = false;
String g_coverBook;
String g_coverError;
uint32_t g_coverBytes = 0;
const char kCoverUploadTmp[] = "/books/.covers/.upload-cover.tmp";

void closeCoverUpload(bool removeTmp) {
  if (g_coverOpen) {
    g_coverFile.close();
    g_coverOpen = false;
  }
  if (removeTmp && g_sdReady) SD.remove(kCoverUploadTmp);
}

void handleCoverFile() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    g_coverRejected = false;
    g_coverPinBad = false;
    g_coverError = "";
    g_coverBytes = 0;
    g_coverBook = coverBookArg();
    String pinErr;
    if (!checkPin(pinErr)) {
      g_coverRejected = true;
      g_coverPinBad = true;
      g_coverError = pinErr;
    } else if (g_coverBook.length() == 0) {
      g_coverRejected = true;
      g_coverError = "That book is not on the card.";
    } else {
      SD.mkdir(BOOKS_DIR);
      SD.mkdir("/books/.covers");
      SD.remove(kCoverUploadTmp);
      g_coverFile = SD.open(kCoverUploadTmp, FILE_WRITE);
      g_coverOpen = (bool)g_coverFile;
      if (!g_coverOpen) {
        g_coverRejected = true;
        g_coverError = "Could not open the SD card for writing.";
      }
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (g_coverRejected || !g_coverOpen) return;
    g_coverBytes += upload.currentSize;
    if (g_coverBytes > coverfeat::kCoverBytes) {
      g_coverRejected = true;
      g_coverError = "Cover picture data is the wrong size.";
      closeCoverUpload(true);
      return;
    }
    if (g_coverFile.write(upload.buf, upload.currentSize) !=
        upload.currentSize) {
      g_coverRejected = true;
      g_coverError = "SD card write failed (card full?).";
      closeCoverUpload(true);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (g_coverOpen) {
      g_coverFile.close();
      g_coverOpen = false;
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    g_coverRejected = true;
    g_coverError = "Cover upload was interrupted.";
    closeCoverUpload(true);
  }
}

void handleCoverDone() {
  bool ok = false;
  if (!g_coverRejected &&
      coverfeat::validCoverSize(g_coverBytes) &&
      g_coverBook.length() > 0) {
    String path = coverPathForBook(g_coverBook);
    SD.remove(path);
    ok = SD.rename(kCoverUploadTmp, path);
    if (ok) SD.remove(coverNonePathForBook(g_coverBook));
  }
  if (!ok) {
    closeCoverUpload(true);
    if (g_coverError.length() == 0)
      g_coverError = "Cover picture data is the wrong size.";
  }
  if (ok) {
    g_changed = true;
    g_lastResult = "Cover set: " + g_coverBook;
    Serial.print("[book-upload] cover set ");
    Serial.println(g_coverBook);
  }
  server.send(ok ? 200 : (g_coverPinBad ? 403 : 400), "text/plain",
              ok ? "Cover set for " + g_coverBook : g_coverError);
}

// POST /cover-remove (book=<name>) — back to the placeholder;
// embedded EPUB covers are not re-extracted after removal.
void handleCoverRemove() {
  String err;
  if (!checkPin(err)) {
    server.send(403, "text/plain", err);
    return;
  }
  String name = coverBookArg();
  if (name.length() == 0 || !coverRemove(name)) {
    server.send(400, "text/plain", "That book is not on the card.");
    return;
  }
  g_changed = true;
  g_lastResult = "Cover removed: " + name;
  server.send(200, "text/plain", "Cover removed for " + name);
}


// ---------------------------------------------------------------- backup
// GET /backup?books=1 — stream a backup ZIP. PIN required.
void handleBackupDownload() {
  String err;
  if (!checkPin(err)) {
    server.send(403, "text/plain", err);
    return;
  }
  bool includeBooks = server.arg("books") == "1";
  std::vector<BackupEntry> plan;
  BackupSummary summary;
  if (!backupBuildPlan(includeBooks, plan, summary, err)) {
    server.send(400, "text/plain", err);
    return;
  }
  server.setContentLength(backupZipSize(plan));
  server.sendHeader("Content-Disposition",
                    "attachment; filename=eink-backup.zip");
  server.send(200, "application/zip", "");
  WiFiClient client = server.client();
  bool ok = backupStream(
      plan,
      [&](const uint8_t *data, size_t len) {
        return client.write(data, len) == len;
      },
      err);
  Serial.print("[backup] download ");
  Serial.println(ok ? summary.describe() : ("failed: " + err));
  if (ok) {
    g_lastResult = "Backup downloaded: " + summary.describe();
    g_changed = true;
  }
}

// POST /restore — multipart pin + backup file, streamed to a
// staged temp file, validated, then a summary + confirm form.
// Nothing is applied until POST /restore-apply.
const char kRestoreUploadTmp[] = "/books/.restore-upload.tmp";
File g_restoreFile;
bool g_restoreOpen = false;
bool g_restoreRejected = false;
bool g_restorePinBad = false;
String g_restoreError;
uint32_t g_restoreBytes = 0;
const uint32_t kMaxRestoreBytes = 512UL * 1024 * 1024;

void closeRestoreUpload(bool removeTmp) {
  if (g_restoreOpen) {
    g_restoreFile.close();
    g_restoreOpen = false;
  }
  if (removeTmp && g_sdReady) SD.remove(kRestoreUploadTmp);
}

void handleRestoreFile() {
  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    g_restoreRejected = false;
    g_restorePinBad = false;
    g_restoreError = "";
    g_restoreBytes = 0;
    String pinErr;
    if (!checkPin(pinErr)) {
      g_restoreRejected = true;
      g_restorePinBad = true;
      g_restoreError = pinErr;
    } else if (!g_sdReady) {
      g_restoreRejected = true;
      g_restoreError = "No SD card in the device.";
    } else {
      SD.mkdir(BOOKS_DIR);
      SD.remove(kRestoreUploadTmp);
      g_restoreFile = SD.open(kRestoreUploadTmp, FILE_WRITE);
      g_restoreOpen = (bool)g_restoreFile;
      if (!g_restoreOpen) {
        g_restoreRejected = true;
        g_restoreError = "Could not open the SD card for writing.";
      }
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (g_restoreRejected || !g_restoreOpen) return;
    g_restoreBytes += upload.currentSize;
    if (g_restoreBytes > kMaxRestoreBytes) {
      g_restoreRejected = true;
      g_restoreError = "Backup file is larger than 512 MB.";
      closeRestoreUpload(true);
      return;
    }
    if (g_restoreFile.write(upload.buf, upload.currentSize) !=
        upload.currentSize) {
      g_restoreRejected = true;
      g_restoreError = "SD card write failed (card full?).";
      closeRestoreUpload(true);
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (g_restoreOpen) {
      g_restoreFile.close();
      g_restoreOpen = false;
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    g_restoreRejected = true;
    g_restoreError = "Restore upload was interrupted.";
    closeRestoreUpload(true);
  }
}

void handleRestoreDone() {
  String page = pageHead("Restore — E-ink Display");
  BackupSummary summary;
  String err = g_restoreError;
  bool ok = !g_restoreRejected && g_restoreBytes > 0 &&
            backupValidateFile(kRestoreUploadTmp, summary, err);
  if (!ok) {
    closeRestoreUpload(true);
    if (err.length() == 0) err = "That backup could not be read.";
    page += "<h1>Restore failed</h1>\n";
    page += "<p class=\"err\">" + htmlEscape(err) + "</p>\n";
    page += "<p>Nothing was changed on the device.</p>\n";
    page += uploadFormAndList(!g_restorePinBad,
                              g_restorePinBad ? "" : suppliedPin(),
                              g_restorePinBad ? err : "");
    server.send(g_restorePinBad ? 403 : 400, "text/html", page);
    return;
  }
  page += "<h1>Restore this backup?</h1>\n";
  page += "<p class=\"ok\">Backup looks valid: " +
          htmlEscape(summary.describe()) + ".</p>\n";
  page += "<p>Applying replaces your library, shelves, "
          "bookmarks, highlights, progress, settings, flashcards "
          "and habits with the backup's" +
          String(summary.includesBooks
                     ? ", and overwrites same-name books/covers."
                     : ". Book files on the card are kept.") +
          "</p>\n";
  page += "<form method=\"POST\" action=\"/restore-apply\">";
  page += "<input type=\"hidden\" name=\"pin\" value=\"" +
          htmlEscape(suppliedPin()) + "\">";
  page += "<button type=\"submit\">Apply restore</button></form>\n";
  page += "<p><a href=\"/?pin=" + htmlEscape(suppliedPin()) +
          "\">Cancel — back to upload page</a></p>\n";
  page += "</body></html>\n";
  server.send(200, "text/html", page);
}

// POST /restore-apply — apply the staged, validated backup.
void handleRestoreApply() {
  String page = pageHead("Restore — E-ink Display");
  String err;
  if (!checkPin(err)) {
    page += "<h1>Restore failed</h1>\n";
    page += "<p class=\"err\">" + htmlEscape(err) + "</p>\n";
    page += uploadFormAndList(false, "", err);
    server.send(403, "text/html", page);
    return;
  }
  BackupSummary summary;
  bool ok = backupApplyFile(kRestoreUploadTmp, summary, err);
  SD.remove(kRestoreUploadTmp);
  if (ok) {
    g_changed = true;
    g_lastResult = "Restored backup: " + summary.describe();
    page += "<h1>Restored</h1>\n";
    page += "<p class=\"ok\">" + htmlEscape(summary.describe()) +
            " applied. Exit the Upload screen on the device to "
            "see your library.</p>\n";
  } else {
    page += "<h1>Restore failed</h1>\n";
    page += "<p class=\"err\">" + htmlEscape(err) + "</p>\n";
  }
  page += uploadFormAndList(true, suppliedPin(), "");
  server.send(ok ? 200 : 400, "text/html", page);
}

void handleNotFound() {
  // Captive-portal friendly (AP mode): unknown paths go to the page.
  server.sendHeader("Location", "/");
  server.send(302, "text/plain", "");
}

void registerRoutes() {
  if (g_routesRegistered) return;
  static const char *kHeaders[] = {"X-Upload-Ajax", "X-Upload-Pin"};
  server.collectHeaders(kHeaders, 2);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/list", HTTP_GET, handleList);
  server.on("/upload", HTTP_POST, handleUploadDone, handleUploadFile);
  server.on("/delete", HTTP_POST, handleDelete);
  server.on("/cover", HTTP_GET, handleCoverGet);
  server.on("/cover", HTTP_POST, handleCoverDone, handleCoverFile);
  server.on("/cover-remove", HTTP_POST, handleCoverRemove);
  server.on("/backup", HTTP_GET, handleBackupDownload);
  server.on("/restore", HTTP_POST, handleRestoreDone, handleRestoreFile);
  server.on("/restore-apply", HTTP_POST, handleRestoreApply);
  server.onNotFound(handleNotFound);
  g_routesRegistered = true;
}

bool startAp() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);
  IPAddress apIp(192, 168, 4, 1);
  IPAddress gateway(192, 168, 4, 1);
  IPAddress subnet(255, 255, 255, 0);
  WiFi.softAPConfig(apIp, gateway, subnet);
  bool apOk = (strlen(UPLOAD_AP_PASS) == 0)
                  ? WiFi.softAP(UPLOAD_AP_SSID)
                  : WiFi.softAP(UPLOAD_AP_SSID, UPLOAD_AP_PASS);
  if (!apOk) return false;
  dnsServer.start(kDnsPort, "*", WiFi.softAPIP());
  Serial.print("[book-upload] AP up: ");
  Serial.print(UPLOAD_AP_SSID);
  Serial.print(" @ ");
  Serial.println(WiFi.softAPIP());
  return true;
}

}  // namespace

// ---------------------------------------------------------------- public API

bool bookUploadBegin() {
  if (g_active) return g_serving;
  g_active = true;
  g_serving = false;
  g_usingAp = false;
  g_changed = false;
  g_uploadedCount = 0;
  g_lastResult = "";
  g_error = "";
  // New random 4-digit PIN every session (shown on the Upload
  // screen; the web page must present it for upload/list/delete).
  char pinBuf[5];
  snprintf(pinBuf, sizeof(pinBuf), "%04u",
           (unsigned)(esp_random() % 10000));
  g_pin = pinBuf;
  g_pinFailCount = 0;
  g_pinLockUntilMs = 0;

  // Card first: no SD, no server — the screen says so plainly.
  // refreshSd() also picks up a card inserted after boot.
  g_sdReady = Store::refreshSd();
  if (!g_sdReady) {
    g_error = "No SD card found.";
    Serial.println("[book-upload] no SD card");
    return false;
  }
  SD.mkdir(BOOKS_DIR);

  // Known WiFi if available, own AP otherwise.
  if (WiFi.status() == WL_CONNECTED || wifiSetupConnectSaved()) {
    g_usingAp = false;
    Serial.print("[book-upload] serving on WiFi @ ");
    Serial.println(WiFi.localIP());
  } else if (startAp()) {
    g_usingAp = true;
  } else {
    g_error = "Could not start WiFi.";
    Serial.println("[book-upload] WiFi/AP start failed");
    return false;
  }

  registerRoutes();
  server.begin();
  g_serving = true;
  return true;
}

bool bookUploadLoop() {
  if (!g_active || !g_serving) return false;
  if (g_usingAp) dnsServer.processNextRequest();
  server.handleClient();
  bool changed = g_changed;
  g_changed = false;
  return changed;
}

void bookUploadStop() {
  if (!g_active) return;
  closeUploadFile(true);  // drop any half-finished upload
  closeRestoreUpload(true);  // staged restore expires with session
  if (g_serving) server.stop();
  if (g_usingAp) {
    dnsServer.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);  // back to normal; reconnects on next fetch
  }
  g_active = false;
  g_serving = false;
  g_usingAp = false;
  g_pin = "";
  Serial.println("[book-upload] stopped");
}

bool bookUploadActive() { return g_active; }
bool bookUploadSdReady() { return g_sdReady; }
bool bookUploadUsingAp() { return g_usingAp; }
String bookUploadPin() { return g_active ? g_pin : String(""); }

String bookUploadUrl() {
  if (!g_serving) return "";
  IPAddress ip = g_usingAp ? WiFi.softAPIP() : WiFi.localIP();
  return "http://" + ip.toString() + "/";
}

// Draw a QR code encoding `url`, centred horizontally with its top
// at y, at most maxSize px square (quiet zone included). Returns
// the drawn size in px, or 0 if generation failed / it would be
// too small to scan (caller falls back to text-only). Black
// modules on a white quiet zone, horizontal runs merged so the
// (future) real display gets far fewer fill calls.
int16_t drawQrCode(const String &url, int16_t y, int16_t maxSize) {
  // URL is short (http://192.168.4.1/ etc.); version 4-6 at ECC_LOW
  // holds it easily. Try smallest first for the biggest modules.
  for (uint8_t version = 4; version <= 6; version++) {
    uint8_t modules[512];  // qrcode_getBufferSize(6) = 211
    QRCode qr;
    if (qrcode_initText(&qr, modules, version, ECC_LOW, url.c_str()) != 0)
      continue;  // too long for this version: try the next
    int16_t total = qr.size + 8;  // 4-module quiet zone each side
    int16_t scale = maxSize / total;
    if (scale < 4) return 0;  // too small to scan reliably
    int16_t drawn = total * scale;
    int16_t x0 = (Ui::W - drawn) / 2;
    Ui::filledRect(x0, y, drawn, drawn, false);  // white + quiet zone
    for (uint8_t row = 0; row < qr.size; row++) {
      int16_t runStart = -1;
      for (uint8_t col = 0; col <= qr.size; col++) {
        bool dark = col < qr.size && qrcode_getModule(&qr, col, row);
        if (dark && runStart < 0) runStart = col;
        if (!dark && runStart >= 0) {
          Ui::filledRect(x0 + (runStart + 4) * scale, y + (row + 4) * scale,
                         (col - runStart) * scale, scale, true);
          runStart = -1;
        }
      }
    }
    Serial.print("[book-upload] QR drawn: ");
    Serial.print(url);
    Serial.print(" version=");
    Serial.print(version);
    Serial.print(" px=");
    Serial.println(drawn);
    return drawn;
  }
  Serial.println("[book-upload] QR generation failed, text-only");
  return 0;
}

void bookUploadDraw(const String &timeStr, uint8_t batteryPct) {
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, g_serving);
  Ui::header("Upload books");
  int16_t y = Ui::CONTENT_Y + 64;

  if (!g_sdReady) {
    y += Ui::textWrapped(12, y, Ui::W - 24,
                         "No SD card found. Insert a TF / microSD card, "
                         "then exit and try again.", 2) * 20 + 16;
    y += Ui::textWrapped(12, y, Ui::W - 24,
                         "Your books are stored in /books on the card.", 2) * 20;
  } else if (!g_serving) {
    y += Ui::textWrapped(12, y, Ui::W - 24,
                         g_error.length() > 0 ? g_error
                                               : "Upload page is not running.",
                         2) * 20 + 16;
    y += Ui::textWrapped(12, y, Ui::W - 24,
                         "Exit and try again.", 2) * 20;
  } else {
    // Step 1: get on the right WiFi.
    if (g_usingAp) {
      Ui::textCentered(0, y, Ui::W, "1. Join this WiFi first:", 2);
      y += 30;
      Ui::textCentered(0, y, Ui::W, UPLOAD_AP_SSID, 3, true);
      y += 44;
    } else {
      String step1 = "1. Same WiFi as this device";
      if (WiFi.SSID().length() > 0) step1 += ": " + WiFi.SSID();
      Ui::textCentered(0, y, Ui::W, step1, 2);
      y += 36;
    }
    // Step 2: scan the QR (URL also shown as text underneath).
    Ui::textCentered(0, y, Ui::W, "2. Scan with your phone camera:", 2);
    y += 34;
    int16_t qrRoom = exitY() - y - 212;  // URL + PIN + step 4 + result
    int16_t qrSize = drawQrCode(bookUploadUrl(), y,
                                qrRoom < 400 ? qrRoom : 400);
    if (qrSize > 0) {
      y += qrSize + 14;
    } else {
      // QR failed: big URL as the fallback.
      y += 16;
    }
    Ui::textCentered(0, y, Ui::W, bookUploadUrl(), qrSize > 0 ? 2 : 3, true);
    y += qrSize > 0 ? 34 : 52;
    Ui::textCentered(0, y, Ui::W, "3. Enter this PIN on the page:", 2);
    y += 32;
    Ui::textCentered(0, y, Ui::W, g_pin, 4, true);
    y += 46;
    Ui::textCentered(0, y, Ui::W,
                     "4. Drop or choose your .epub / .txt / .pdf files", 1);
    y += 24;
  }

  if (g_uploadedCount > 0 && y < exitY() - 56) {
    Ui::text(12, y, String(g_uploadedCount) + " uploaded this time", 2, true);
    y += 28;
  }
  if (g_lastResult.length() > 0 && y < exitY() - 28) {
    Ui::textWrapped(12, y, Ui::W - 24, g_lastResult, 1);
  }

  Ui::button(kExitX, exitY(), kExitW, kExitH, "Exit — back to Reader");
  Ui::refresh(false);
}

bool bookUploadTap(int16_t x, int16_t y) {
  return x >= kExitX && x < kExitX + kExitW && y >= exitY() &&
         y < exitY() + kExitH;
}

}  // namespace eink
