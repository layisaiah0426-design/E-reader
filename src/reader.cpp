// reader.cpp — Reader: EPUB/TXT/PDF books from the TF card, book download
// over WiFi to SD, page + scroll modes.
//
// EPUB entries: STORED (method 0) and DEFLATED (method 8, via the
// streaming inflater in inflate.cpp) both open. Any other ZIP
// compression method makes readerOpenBook() return false with the
// on-screen message "This EPUB uses compression this build cannot open
// — convert to TXT".
//
// All drawing goes through Ui:: — no display.* / GxEPD2 calls.

#include "reader.h"

#include <SD.h>
#include <FS.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include "config.h"
#include "inflate.h"
#include "pdf_text.h"
#include "store.h"
#include "ui.h"

namespace eink {

namespace {

// ------------------------------------------------------------------ constants
const int kReadingWpm = 200;
const int16_t kMargin = 12;
const int16_t kRowH = 56;
const int kMaxListRows = 12;
const int16_t kSwipeMinPx = 30;
const uint32_t kChunkSize = 4096;  // download + file-read chunk size
const uint32_t kMaxEntryBytes = 16u * 1024 * 1024;  // per-EPUB-entry cap

const char *kEpubBlockedMsg =
    "This EPUB uses compression this build cannot open — convert to TXT";
const uint32_t kMaxPdfTextBytes = 4u * 1024 * 1024;  // extracted-text cap
const char *kPdfCacheDir = "/books/.cache";

// ------------------------------------------------------------------ state
bool s_open = false;
ReaderBook s_current;
Settings s_settings;
uint8_t s_fontSize = 2;
bool s_scrollMode = false;
bool s_isEpub = false;
bool s_isPdf = false;

String s_text;                    // full plain text of the open book
std::vector<String> s_lines;      // s_text wrapped for s_fontSize
int s_linesPerPage = 20;
int s_lineOffset = 0;             // top visible line (page + scroll modes)
int s_totalWords = 0;
int s_turns = 0;                  // page turns since open
bool s_fullRefreshPending = false;

struct Chapter {
  String title;
  int startLine = 0;  // index into s_lines
};
std::vector<Chapter> s_chapters;
std::vector<int> s_chapterStartChar;  // char offset in s_text per chapter

// Book list cache: what readerDraw() shows and readerTap() hit-tests.
std::vector<ReaderBook> s_cachedList;
std::vector<BookInfo> s_cachedHosted;
struct RowHit {
  int16_t x, y, w, h;
  int16_t dlX, dlY, dlW, dlH;  // Download button rect (hosted rows)
  bool hasDownload = false;
  int index = -1;
};
std::vector<RowHit> s_rowHits;
String s_notice;  // e.g. EPUB-blocked message, shown above the list
// "Upload books" button on the book list (opens book_upload screen).
int16_t s_uploadBtnY = -1;  // -1 = not drawn (reading page)

// ------------------------------------------------------------------ helpers
uint16_t readU16(File &f) {
  uint8_t b[2];
  if (f.read(b, 2) != 2) return 0;
  return (uint16_t)(b[0] | (b[1] << 8));
}

uint32_t readU32(File &f) {
  uint8_t b[4];
  if (f.read(b, 4) != 4) return 0;
  return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
         ((uint32_t)b[3] << 24);
}

bool endsWithIgnoreCase(const String &s, const char *suffix) {
  int n = (int)strlen(suffix);
  if ((int)s.length() < n) return false;
  String tail = s.substring(s.length() - n);
  tail.toLowerCase();
  String suf = suffix;
  suf.toLowerCase();
  return tail == suf;
}

String baseName(const String &path) {
  int slash = path.lastIndexOf('/');
  return slash >= 0 ? path.substring(slash + 1) : path;
}

String stripExtension(const String &filename) {
  int dot = filename.lastIndexOf('.');
  return dot > 0 ? filename.substring(0, dot) : filename;
}

String bookPath(const String &filename) {
  String p = BOOKS_DIR;
  p += "/";
  p += filename;
  return p;
}

// "books/example.epub" or "example.epub" -> "/books/example.epub".
String hostedTargetPath(const BookInfo &book) {
  String f = book.file;
  while (f.startsWith("/")) f = f.substring(1);
  if (f.startsWith("books/")) {
    String p = "/";
    p += f;
    return p;
  }
  return bookPath(f);
}

int countWords(const String &s) {
  int words = 0;
  bool inWord = false;
  for (int i = 0; i < (int)s.length(); i++) {
    char c = s[i];
    bool ws = (c == ' ' || c == '\n' || c == '\r' || c == '\t');
    if (!ws && !inWord) {
      words++;
      inWord = true;
    } else if (ws) {
      inWord = false;
    }
  }
  return words;
}

// Tiny JSON int-field reader for the small progress blobs we write.
bool jsonIntField(const String &json, const char *field, int &out) {
  String key = "\"";
  key += field;
  key += "\":";
  int i = json.indexOf(key);
  if (i < 0) return false;
  i += key.length();
  while (i < (int)json.length() && json[i] == ' ') i++;
  int j = i;
  if (j < (int)json.length() && (json[j] == '-')) j++;
  while (j < (int)json.length() && isDigit(json[j])) j++;
  if (j == i) return false;
  out = json.substring(i, j).toInt();
  return true;
}

String progressKey(const String &filename) {
  String k = "reader:";
  k += filename;
  return k;
}

int savedProgressPct(const String &filename) {
  String raw = Store::loadGame(progressKey(filename));
  if (raw.length() == 0) return 0;
  int pct = 0;
  if (!jsonIntField(raw, "pct", pct)) return 0;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

void saveProgress() {
  if (!s_open) return;
  int pct = readerPagePct();
  String json = "{\"page\":";
  json += String(s_linesPerPage > 0 ? s_lineOffset / s_linesPerPage : 0);
  json += ",\"line\":";
  json += String(s_lineOffset);
  json += ",\"chapter\":";
  json += String(0);  // chapter index is derived from line on restore
  json += ",\"pct\":";
  json += String(pct);
  json += "}";
  Store::saveGame(progressKey(s_current.filename), json);
}

int maxLineOffset() {
  int total = (int)s_lines.size();
  if (total == 0) return 0;
  if (s_scrollMode) return total - 1;
  int m = total - s_linesPerPage;
  return m > 0 ? m : 0;
}

void clampOffset() {
  if (s_lineOffset < 0) s_lineOffset = 0;
  int m = maxLineOffset();
  if (s_lineOffset > m) s_lineOffset = m;
}

int currentChapterIndex() {
  int idx = 0;
  for (int i = 0; i < (int)s_chapters.size(); i++) {
    if (s_chapters[i].startLine <= s_lineOffset) idx = i;
    else break;
  }
  return idx;
}

// Wrap one paragraph into lines of at most maxCharsPerLine, by words
// (long words are hard-split). Appends to `out`.
void wrapParagraph(const String &para, int16_t maxChars, std::vector<String> &out) {
  if (para.length() == 0) {
    out.push_back("");
    return;
  }
  String line;
  int start = 0;
  int len = para.length();
  while (start < len) {
    // Skip leading spaces.
    while (start < len && para[start] == ' ') start++;
    if (start >= len) break;
    int end = para.indexOf(' ', start);
    if (end < 0) end = len;
    String word = para.substring(start, end);
    // Hard-split an over-long word.
    while ((int)word.length() > maxChars) {
      if (line.length() > 0) {
        out.push_back(line);
        line = "";
      }
      out.push_back(word.substring(0, maxChars));
      word = word.substring(maxChars);
    }
    if (line.length() == 0) {
      line = word;
    } else if ((int)(line.length() + 1 + word.length()) <= maxChars) {
      line += " ";
      line += word;
    } else {
      out.push_back(line);
      line = word;
    }
    start = end + 1;
  }
  if (line.length() > 0 || out.empty()) out.push_back(line);
}

// Chapter titles in load order; repaginate() pairs them with start lines.
std::vector<String> g_chapterTitles;

void repaginate() {
  uint8_t size = s_fontSize < 1 ? 1 : (s_fontSize > 3 ? 3 : s_fontSize);
  int16_t lineH = 8 * size + 4;
  // Title row (~44 px) + bottom % / time-left row (~40 px).
  int availH = Ui::CONTENT_H - 44 - 40;
  s_linesPerPage = availH / lineH;
  if (s_linesPerPage < 1) s_linesPerPage = 1;

  int16_t maxChars = (Ui::W - 2 * kMargin) / Ui::charWidth(size);
  if (maxChars < 1) maxChars = 1;

  s_lines.clear();
  s_chapters.clear();
  size_t nextBoundary = 0;
  int charPos = 0;  // char offset in s_text at the start of this paragraph
  int start = 0;
  while (true) {
    int nl = s_text.indexOf('\n', start);
    String para = (nl < 0) ? s_text.substring(start) : s_text.substring(start, nl);
    // A chapter starts at this paragraph: record its first line.
    while (nextBoundary < s_chapterStartChar.size() &&
           charPos >= s_chapterStartChar[nextBoundary]) {
      Chapter ch;
      ch.title = "";
      ch.startLine = (int)s_lines.size();
      s_chapters.push_back(ch);
      nextBoundary++;
    }
    wrapParagraph(para, maxChars, s_lines);
    if (nl < 0) break;
    charPos = nl + 1;
    start = nl + 1;
  }
  // Fill chapter titles now that start lines are known.
  for (int i = 0; i < (int)s_chapters.size() && i < (int)g_chapterTitles.size(); i++) {
    s_chapters[i].title = g_chapterTitles[i];
  }
  clampOffset();
}

// ------------------------------------------------------------------ EPUB/ZIP
struct ZipEntry {
  String name;
  uint16_t method = 0;  // 0 = STORED, 8 = DEFLATED
  uint32_t compSize = 0;
  uint32_t uncompSize = 0;
  uint32_t localOffset = 0;
};

// Find the End Of Central Directory record by scanning the tail of the
// file, then parse the central directory. Returns false on bad ZIP.
bool parseCentralDirectory(File &f, std::vector<ZipEntry> &entries) {
  entries.clear();
  uint32_t fileSize = f.size();
  if (fileSize < 22) return false;
  // EOCD is within the last 64 KB + 22 bytes.
  uint32_t winStart = fileSize > 65557 ? fileSize - 65557 : 0;
  uint32_t winLen = fileSize - winStart;
  uint32_t eocdOff = 0;
  bool found = false;
  uint8_t buf[kChunkSize];
  uint32_t pos = winStart;
  // Keep a 3-byte overlap between chunks so the signature is not split.
  uint8_t tail[3];
  int tailLen = 0;
  while (pos < fileSize && !found) {
    uint32_t want = fileSize - pos;
    if (want > kChunkSize) want = kChunkSize;
    f.seek(pos);
    int n = f.read(buf, want);
    if (n <= 0) break;
    int scanFrom = 0;
    // Prepend the previous chunk's tail for the overlap scan.
    if (tailLen > 0) {
      // Check signatures spanning the boundary by scanning tail+head.
      uint8_t tmp[3 + 16];
      memcpy(tmp, tail, tailLen);
      int cp = n < 16 ? n : 16;
      memcpy(tmp + tailLen, buf, cp);
      for (int i = 0; i + 4 <= tailLen + cp; i++) {
        if (tmp[i] == 'P' && tmp[i + 1] == 'K' && tmp[i + 2] == 0x05 && tmp[i + 3] == 0x06) {
          eocdOff = pos - tailLen + i;
          found = true;
          break;
        }
      }
      if (found) break;
    }
    for (int i = scanFrom; i + 4 <= n; i++) {
      if (buf[i] == 'P' && buf[i + 1] == 'K' && buf[i + 2] == 0x05 && buf[i + 3] == 0x06) {
        eocdOff = pos + i;
        found = true;
        break;
      }
    }
    if (found) break;
    tailLen = n >= 3 ? 3 : n;
    memcpy(tail, buf + n - tailLen, tailLen);
    pos += n;
  }
  (void)winLen;
  if (!found) return false;

  f.seek(eocdOff + 10);
  uint16_t cdCount = readU16(f);
  f.seek(eocdOff + 16);
  uint32_t cdOffset = readU32(f);
  if (cdCount == 0 || cdOffset == 0 || cdOffset >= fileSize) return false;

  f.seek(cdOffset);
  for (int i = 0; i < cdCount; i++) {
    uint8_t sig[4];
    if (f.read(sig, 4) != 4) return false;
    if (!(sig[0] == 'P' && sig[1] == 'K' && sig[2] == 0x01 && sig[3] == 0x02)) return false;
    f.seek(f.position() + 6);  // version made by / needed, flags
    ZipEntry e;
    e.method = readU16(f);
    f.seek(f.position() + 8);  // mod time/date, crc32
    e.compSize = readU32(f);
    e.uncompSize = readU32(f);
    uint16_t nameLen = readU16(f);
    uint16_t extraLen = readU16(f);
    uint16_t commentLen = readU16(f);
    f.seek(f.position() + 8);  // disk, int attrs, ext attrs
    e.localOffset = readU32(f);
    if (nameLen == 0 || nameLen > 512) return false;
    char nameBuf[513];
    if (f.read((uint8_t *)nameBuf, nameLen) != nameLen) return false;
    nameBuf[nameLen] = '\0';
    e.name = String(nameBuf);
    f.seek(f.position() + extraLen + commentLen);
    entries.push_back(e);
  }
  return true;
}

const ZipEntry *findEntry(const std::vector<ZipEntry> &entries, const String &name) {
  for (const auto &e : entries) {
    if (e.name == name) return &e;
  }
  return nullptr;
}

enum EntryResult { ENTRY_OK, ENTRY_UNSUPPORTED, ENTRY_ERROR };

struct InflateFileSource {
  File *file;
  uint32_t remaining;  // compressed bytes left in this entry
};

bool inflateReadFromFile(void *ctx, uint8_t *buf, size_t len, size_t &got) {
  InflateFileSource *src = (InflateFileSource *)ctx;
  got = 0;
  if (src->remaining == 0) return true;  // end of entry
  size_t want = len < src->remaining ? len : src->remaining;
  int n = src->file->read(buf, want);
  if (n < 0) return false;
  got = (size_t)n;
  src->remaining -= (uint32_t)n;
  return true;
}

bool inflateAppendToString(void *ctx, const uint8_t *buf, size_t len) {
  return ((String *)ctx)->concat(buf, (unsigned int)len);
}

// Read one ZIP entry's decompressed bytes into `out`. STORED entries
// are copied in chunks; DEFLATED entries stream through inflateRaw()
// (bounded ~40 KB of buffers + window, output appended in 4 KB
// chunks). Other methods -> ENTRY_UNSUPPORTED.
EntryResult readEntry(File &f, const ZipEntry &e, String &out) {
  if (e.method != 0 && e.method != 8) return ENTRY_UNSUPPORTED;
  if (e.uncompSize > kMaxEntryBytes) return ENTRY_ERROR;
  f.seek(e.localOffset);
  uint8_t sig[4];
  if (f.read(sig, 4) != 4) return ENTRY_ERROR;
  if (!(sig[0] == 'P' && sig[1] == 'K' && sig[2] == 0x03 && sig[3] == 0x04))
    return ENTRY_ERROR;
  f.seek(f.position() + 22);
  uint16_t nameLen = readU16(f);
  uint16_t extraLen = readU16(f);
  uint32_t dataOff = e.localOffset + 30 + nameLen + extraLen;
  f.seek(dataOff);
  out = "";
  if (e.uncompSize > 0) out.reserve(e.uncompSize);

  if (e.method == 0) {
    uint8_t buf[kChunkSize];
    uint32_t remaining = e.compSize;
    while (remaining > 0) {
      uint32_t want = remaining > kChunkSize ? kChunkSize : remaining;
      int n = f.read(buf, want);
      if (n <= 0) return ENTRY_ERROR;
      if (!out.concat(buf, (unsigned int)n)) return ENTRY_ERROR;
      remaining -= n;
    }
    return ENTRY_OK;
  }

  InflateFileSource src{&f, e.compSize};
  InflateSource source{inflateReadFromFile, &src};
  InflateSink sink{inflateAppendToString, &out};
  if (!inflateRaw(source, sink, e.uncompSize, kMaxEntryBytes)) {
    Serial.println("[reader] EPUB entry failed to inflate");
    return ENTRY_ERROR;
  }
  return ENTRY_OK;
}

// Attribute value: attr="..." — returns "" if absent.
String xmlAttr(const String &tag, const char *attr) {
  String key = attr;
  key += "=\"";
  int i = tag.indexOf(key);
  if (i < 0) return "";
  i += key.length();
  int j = tag.indexOf('"', i);
  if (j < 0) return "";
  return tag.substring(i, j);
}

// Text between <open...> and </close>, "" if absent.
String xmlElementText(const String &xml, const String &openTag, const String &closeTag) {
  int i = xml.indexOf(openTag);
  if (i < 0) {
    // Tolerate attributes on the open tag: <dc:title ...>
    String prefix = openTag.substring(0, openTag.length() - 1);
    i = xml.indexOf(prefix);
    if (i < 0) return "";
    int gt = xml.indexOf('>', i);
    if (gt < 0) return "";
    i = gt + 1;
  } else {
    i += openTag.length();
  }
  int j = xml.indexOf(closeTag, i);
  if (j < 0) return "";
  return xml.substring(i, j);
}

void decodeEntities(String &s) {
  s.replace("&amp;", "&");
  s.replace("&lt;", "<");
  s.replace("&gt;", ">");
  s.replace("&quot;", "\"");
  s.replace("&apos;", "'");
  s.replace("&#39;", "'");
  s.replace("&#x27;", "'");
  s.replace("&#34;", "\"");
  s.replace("&nbsp;", " ");
  // Numeric character references &#NN; (printable ASCII only).
  int i = 0;
  while ((i = s.indexOf("&#", i)) >= 0) {
    int semi = s.indexOf(';', i);
    if (semi < 0 || semi - i > 6) {
      i += 2;
      continue;
    }
    String num = s.substring(i + 2, semi);
    bool hex = num.startsWith("x") || num.startsWith("X");
    long v = hex ? strtol(num.substring(1).c_str(), nullptr, 16)
                 : strtol(num.c_str(), nullptr, 10);
    if (v >= 32 && v < 127) {
      String rep;
      rep += (char)v;
      s = s.substring(0, i) + rep + s.substring(semi + 1);
      i += 1;
    } else {
      i = semi + 1;
    }
  }
}

// Strip HTML tags to plain text. Block tags become newlines; <script>
// and <style> contents are dropped.
String stripHtml(const String &html) {
  String out;
  int i = 0;
  int len = html.length();
  while (i < len) {
    if (html[i] == '<') {
      int gt = html.indexOf('>', i);
      if (gt < 0) break;
      String tag = html.substring(i, gt + 1);
      String low = tag;
      low.toLowerCase();
      if (low.startsWith("<script") || low.startsWith("<style")) {
        String close = low.startsWith("<script") ? "</script>" : "</style>";
        int end = html.indexOf(close, gt + 1);
        if (end < 0) break;
        i = end + close.length();
        continue;
      }
      if (low.startsWith("<p") || low.startsWith("<br") || low.startsWith("<h1") ||
          low.startsWith("<h2") || low.startsWith("<h3") || low.startsWith("<h4") ||
          low.startsWith("<h5") || low.startsWith("<h6") || low.startsWith("<div") ||
          low.startsWith("<li") || low.startsWith("<tr") || low.startsWith("</p") ||
          low.startsWith("</h1") || low.startsWith("</h2") || low.startsWith("</h3") ||
          low.startsWith("</div")) {
        if (out.length() > 0 && !out.endsWith("\n")) out += "\n";
      }
      i = gt + 1;
    } else {
      int lt = html.indexOf('<', i);
      if (lt < 0) lt = len;
      out += html.substring(i, lt);
      i = lt;
    }
  }
  decodeEntities(out);
  out.replace("\r\n", "\n");
  out.replace("\r", "\n");
  return out;
}

String chapterTitleFromXhtml(const String &xhtml) {
  String t = xmlElementText(xhtml, "<title>", "</title>");
  if (t.length() > 0) {
    decodeEntities(t);
    t.trim();
    return t;
  }
  t = xmlElementText(xhtml, "<h1>", "</h1>");
  if (t.length() > 0) {
    // <h1> may carry attributes; xmlElementText tolerates that.
    t = stripHtml(t);
    t.trim();
    return t;
  }
  return "";
}


// Resolve a manifest href against the OPF directory: drop any
// #fragment, percent-decode (%20 etc.), and fold "." / ".." segments
// so the result matches a ZIP entry name.
String resolveEntryPath(const String &opfDir, const String &href) {
  String h = href;
  int hash = h.indexOf('#');
  if (hash >= 0) h = h.substring(0, hash);
  String decoded;
  for (int i = 0; i < (int)h.length(); i++) {
    if (h[i] == '%' && i + 2 < (int)h.length() && isxdigit(h[i + 1]) &&
        isxdigit(h[i + 2])) {
      char hex[3] = {h[i + 1], h[i + 2], '\0'};
      decoded += (char)strtol(hex, nullptr, 16);
      i += 2;
    } else {
      decoded += h[i];
    }
  }
  String joined = decoded.startsWith("/")
                      ? decoded.substring(1)
                      : (opfDir.length() > 0 ? opfDir + "/" + decoded : decoded);
  String parts[32];
  int nParts = 0;
  int start = 0;
  while (start <= (int)joined.length()) {
    int slash = joined.indexOf('/', start);
    String seg = slash < 0 ? joined.substring(start)
                           : joined.substring(start, slash);
    if (seg == "..") {
      if (nParts > 0) nParts--;
    } else if (seg.length() > 0 && seg != "." && nParts < 32) {
      parts[nParts++] = seg;
    }
    if (slash < 0) break;
    start = slash + 1;
  }
  String out;
  for (int i = 0; i < nParts; i++) {
    if (i > 0) out += "/";
    out += parts[i];
  }
  return out;
}

enum EpubResult { EPUB_OK, EPUB_UNSUPPORTED, EPUB_ERROR };

// Load an EPUB into plain text + chapter titles. STORED and DEFLATED
// entries open; an entry in any other compression method ->
// EPUB_UNSUPPORTED.
EpubResult loadEpub(const String &path, String &fullText) {
  fullText = "";
  g_chapterTitles.clear();
  s_chapterStartChar.clear();
  File f = SD.open(path, FILE_READ);
  if (!f) return EPUB_ERROR;
  std::vector<ZipEntry> entries;
  if (!parseCentralDirectory(f, entries)) {
    f.close();
    return EPUB_ERROR;
  }

  // container.xml -> OPF path.
  const ZipEntry *container = findEntry(entries, "META-INF/container.xml");
  if (!container) {
    f.close();
    return EPUB_ERROR;
  }
  String containerXml;
  EntryResult cr = readEntry(f, *container, containerXml);
  if (cr != ENTRY_OK) {
    f.close();
    return cr == ENTRY_UNSUPPORTED ? EPUB_UNSUPPORTED : EPUB_ERROR;
  }
  String opfPath;
  int ri = containerXml.indexOf("<rootfile");
  if (ri >= 0) {
    int gt = containerXml.indexOf('>', ri);
    if (gt > ri) opfPath = xmlAttr(containerXml.substring(ri, gt + 1), "full-path");
  }
  if (opfPath.length() == 0) {
    f.close();
    return EPUB_ERROR;
  }
  const ZipEntry *opf = findEntry(entries, opfPath);
  if (!opf) {
    f.close();
    return EPUB_ERROR;
  }
  String opfXml;
  EntryResult orr = readEntry(f, *opf, opfXml);
  if (orr != ENTRY_OK) {
    f.close();
    return orr == ENTRY_UNSUPPORTED ? EPUB_UNSUPPORTED : EPUB_ERROR;
  }

  // OPF directory, for resolving manifest hrefs.
  String opfDir = "";
  int slash = opfPath.lastIndexOf('/');
  if (slash > 0) opfDir = opfPath.substring(0, slash);

  // Manifest: id -> href (XHTML items only matter for the spine).
  struct ManifestItem {
    String id;
    String href;
  };
  std::vector<ManifestItem> manifest;
  int pos = 0;
  while (true) {
    int it = opfXml.indexOf("<item ", pos);
    if (it < 0) break;
    int gt = opfXml.indexOf('>', it);
    if (gt < 0) break;
    String tag = opfXml.substring(it, gt + 1);
    ManifestItem mi;
    mi.id = xmlAttr(tag, "id");
    mi.href = xmlAttr(tag, "href");
    String mt = xmlAttr(tag, "media-type");
    if (mi.id.length() > 0 && mi.href.length() > 0 &&
        (mt == "application/xhtml+xml" || mt == "text/html")) {
      manifest.push_back(mi);
    }
    pos = gt + 1;
  }

  // Spine order: idref list.
  std::vector<String> spine;
  pos = 0;
  while (true) {
    int it = opfXml.indexOf("<itemref ", pos);
    if (it < 0) break;
    int gt = opfXml.indexOf('>', it);
    if (gt < 0) break;
    String idref = xmlAttr(opfXml.substring(it, gt + 1), "idref");
    if (idref.length() > 0) spine.push_back(idref);
    pos = gt + 1;
  }
  if (spine.empty()) {
    f.close();
    return EPUB_ERROR;
  }

  for (const String &idref : spine) {
    String href;
    for (const auto &mi : manifest) {
      if (mi.id == idref) {
        href = mi.href;
        break;
      }
    }
    if (href.length() == 0) continue;
    String entryPath = resolveEntryPath(opfDir, href);
    const ZipEntry *xhtml = findEntry(entries, entryPath);
    if (!xhtml) continue;  // missing chapter file: skip it
    String raw;
    EntryResult xr = readEntry(f, *xhtml, raw);
    if (xr != ENTRY_OK) {
      f.close();
      return xr == ENTRY_UNSUPPORTED ? EPUB_UNSUPPORTED : EPUB_ERROR;
    }
    String title = chapterTitleFromXhtml(raw);
    if (title.length() == 0) title = baseName(entryPath);
    String text = stripHtml(raw);
    text.trim();
    if (text.length() == 0) continue;
    if (fullText.length() > 0) fullText += "\n\n";
    s_chapterStartChar.push_back(fullText.length());
    g_chapterTitles.push_back(title);
    fullText += text;
  }
  f.close();
  if (fullText.length() == 0) return EPUB_ERROR;
  return EPUB_OK;
}

// Best-effort EPUB <dc:title> for the book list ("" if anything is
// unparseable — caller uses filename).
String epubTitleFromFile(const String &path) {
  File f = SD.open(path, FILE_READ);
  if (!f) return "";
  std::vector<ZipEntry> entries;
  if (!parseCentralDirectory(f, entries)) {
    f.close();
    return "";
  }
  const ZipEntry *container = findEntry(entries, "META-INF/container.xml");
  if (!container) {
    f.close();
    return "";
  }
  String containerXml;
  if (readEntry(f, *container, containerXml) != ENTRY_OK) {
    f.close();
    return "";
  }
  String opfPath;
  int ri = containerXml.indexOf("<rootfile");
  if (ri >= 0) {
    int gt = containerXml.indexOf('>', ri);
    if (gt > ri) opfPath = xmlAttr(containerXml.substring(ri, gt + 1), "full-path");
  }
  if (opfPath.length() == 0) {
    f.close();
    return "";
  }
  const ZipEntry *opf = findEntry(entries, opfPath);
  if (!opf) {
    f.close();
    return "";
  }
  String opfXml;
  if (readEntry(f, *opf, opfXml) != ENTRY_OK) {
    f.close();
    return "";
  }
  f.close();
  String title = xmlElementText(opfXml, "<dc:title>", "</dc:title>");
  decodeEntities(title);
  title.trim();
  return title;
}

// ------------------------------------------------------------------ TXT load
bool loadTxt(const String &path, String &out) {
  File f = SD.open(path, FILE_READ);
  if (!f) return false;
  out = "";
  uint8_t buf[kChunkSize];
  while (f.available()) {
    int n = f.read(buf, kChunkSize);
    if (n <= 0) break;
    for (int i = 0; i < n; i++) out += (char)buf[i];
  }
  f.close();
  out.replace("\r\n", "\n");
  out.replace("\r", "\n");
  return out.length() > 0;
}

// ------------------------------------------------------------------ PDF load
// Extracted text is cached in /books/.cache/<stem>.txt with a
// "#eink-pdf-cache v1 size=<pdf bytes>" header line, validated
// against the PDF's size, so re-opening a PDF is as fast as TXT
// and a replaced PDF (same name, different size) re-extracts.
String pdfCachePath(const String &filename) {
  return String(kPdfCacheDir) + "/" + stripExtension(filename) + ".txt";
}

struct PdfFileCtx {
  File *file;
};
bool pdfFileReadAt(void *ctx, uint32_t offset, uint8_t *buf, size_t len,
                   size_t &got) {
  File *f = ((PdfFileCtx *)ctx)->file;
  if (!f->seek(offset)) {
    got = 0;
    return offset >= f->size();  // seeking past EOF is just EOF
  }
  int n = f->read(buf, len);
  got = n > 0 ? (size_t)n : 0;
  return true;
}

struct PdfSinkCtx {
  String *text;
  File *cache;  // may be nullptr / closed
};
bool pdfSinkWrite(void *ctx, const char *data, size_t len) {
  PdfSinkCtx *c = (PdfSinkCtx *)ctx;
  c->text->concat(data, (unsigned int)len);
  if (c->cache && *c->cache) c->cache->write((const uint8_t *)data, len);
  return true;
}

PdfResult loadPdf(const String &path, const String &filename, String &out) {
  out = "";
  File pdf = SD.open(path, FILE_READ);
  if (!pdf) return PdfResult::ERROR;
  uint32_t pdfSize = (uint32_t)pdf.size();
  String cachePath = pdfCachePath(filename);

  // Cache hit? Header must match this PDF's size.
  if (SD.exists(cachePath)) {
    File cache = SD.open(cachePath, FILE_READ);
    if (cache) {
      String header = cache.readStringUntil('\n');
      String want = "#eink-pdf-cache v1 size=" + String(pdfSize);
      if (header == want) {
        uint8_t buf[kChunkSize];
        while (cache.available()) {
          int n = cache.read(buf, kChunkSize);
          if (n <= 0) break;
          out.concat((const char *)buf, (unsigned int)n);
        }
        cache.close();
        pdf.close();
        if (out.length() > 0) {
          Serial.println("[reader] PDF text from cache");
          return PdfResult::OK;
        }
        out = "";
      } else {
        cache.close();
      }
    }
  }

  // Extract (streaming from SD; see pdf_text.h for limits), writing
  // the cache sidecar as we go. Removed again if extraction fails.
  SD.mkdir(BOOKS_DIR);
  SD.mkdir(kPdfCacheDir);
  File cache = SD.open(cachePath, FILE_WRITE);
  if (cache) {
    cache.print("#eink-pdf-cache v1 size=");
    cache.print(pdfSize);
    cache.print("\n");
  }
  PdfFileCtx fileCtx{&pdf};
  PdfReader reader{pdfFileReadAt, &fileCtx, pdfSize};
  PdfSinkCtx sinkCtx{&out, &cache};
  PdfTextSink sink{pdfSinkWrite, &sinkCtx};
  uint32_t textBytes = 0;
  PdfResult result = pdfExtractText(reader, sink, kMaxPdfTextBytes, &textBytes);
  if (cache) cache.close();
  pdf.close();
  if (result != PdfResult::OK) {
    SD.remove(cachePath);
    out = "";
  }
  Serial.print("[reader] PDF extract result=");
  Serial.print((int)result);
  Serial.print(" textBytes=");
  Serial.println(textBytes);
  return result;
}

void restoreProgress() {
  String raw = Store::loadGame(progressKey(s_current.filename));
  if (raw.length() == 0) {
    s_lineOffset = 0;
    return;
  }
  int line = 0;
  int pct = 0;
  if (jsonIntField(raw, "line", line)) {
    s_lineOffset = line;
  } else if (jsonIntField(raw, "pct", pct)) {
    s_lineOffset = (pct * (int)s_lines.size()) / 100;
  }
  clampOffset();
}

}  // namespace

// ------------------------------------------------------------------ public API
std::vector<ReaderBook> readerListBooks(const std::vector<BookInfo> &hostedBooks) {
  s_cachedHosted = hostedBooks;
  std::vector<ReaderBook> list;
  std::vector<String> onCardNames;

  if (Store::sdAvailable()) {
    File dir = SD.open(BOOKS_DIR);
    if (dir) {
      while (true) {
        File entry = dir.openNextFile();
        if (!entry) break;
        String name = entry.name();
        // SD library may return the full path; keep the basename.
        name = baseName(name);
        bool isEpub = endsWithIgnoreCase(name, ".epub");
        bool isTxt = endsWithIgnoreCase(name, ".txt");
        bool isPdf = endsWithIgnoreCase(name, ".pdf");
        entry.close();
        if (!isEpub && !isTxt && !isPdf) continue;
        ReaderBook b;
        b.filename = name;
        b.isEpub = isEpub;
        b.isPdf = isPdf;
        b.onCard = true;
        b.progressPct = savedProgressPct(name);
        if (isEpub) {
          String meta = epubTitleFromFile(bookPath(name));
          b.title = meta.length() > 0 ? meta : stripExtension(name);
        } else {
          b.title = stripExtension(name);
        }
        onCardNames.push_back(name);
        list.push_back(b);
      }
      dir.close();
    }
  }

  for (const auto &h : hostedBooks) {
    String fn = baseName(h.file);
    bool already = false;
    for (const auto &n : onCardNames) {
      if (n == fn) {
        already = true;
        break;
      }
    }
    if (already) continue;
    ReaderBook b;
    b.title = h.title.length() > 0 ? h.title : stripExtension(fn);
    b.filename = fn;
    b.isEpub = endsWithIgnoreCase(fn, ".epub");
    b.isPdf = endsWithIgnoreCase(fn, ".pdf");
    b.onCard = false;
    b.progressPct = 0;
    list.push_back(b);
  }

  s_cachedList = list;
  return list;
}

bool readerOpenBook(const ReaderBook &book, const Settings &settings) {
  if (s_open) readerCloseBook();
  if (!book.onCard) return false;
  String path = bookPath(book.filename);
  if (!Store::sdAvailable() && !SD.exists(path)) return false;

  s_settings = settings;
  s_fontSize = settings.fontSize;
  s_scrollMode = settings.readerScrollMode;
  s_isEpub = book.isEpub;
  s_isPdf = book.isPdf;
  s_current = book;
  s_text = "";
  s_lines.clear();
  s_chapters.clear();
  s_chapterStartChar.clear();
  g_chapterTitles.clear();
  s_lineOffset = 0;
  s_turns = 0;
  s_fullRefreshPending = false;

  bool ok = false;
  if (book.isEpub) {
    EpubResult r = loadEpub(path, s_text);
    if (r == EPUB_UNSUPPORTED) {
      s_notice = kEpubBlockedMsg;
      Serial.println("[reader] EPUB blocked: unsupported ZIP compression method");
      s_text = "";
      return false;
    }
    if (r != EPUB_OK) {
      Serial.println("[reader] EPUB could not be parsed");
      return false;
    }
    ok = true;
  } else if (book.isPdf) {
    g_chapterTitles.push_back(book.title);
    s_chapterStartChar.push_back(0);
    PdfResult r = loadPdf(path, book.filename, s_text);
    if (r == PdfResult::ENCRYPTED) {
      s_notice = "This PDF is encrypted / password-protected — this "
                 "reader cannot open it.";
      return false;
    }
    if (r == PdfResult::NO_TEXT) {
      s_notice = "No extractable text in this PDF — it may be scanned "
                 "images. Convert it to TXT or EPUB first.";
      return false;
    }
    if (r != PdfResult::OK) {
      s_notice = "This PDF could not be read.";
      return false;
    }
    ok = true;
  } else {
    g_chapterTitles.push_back(book.title);
    s_chapterStartChar.push_back(0);
    ok = loadTxt(path, s_text);
    if (!ok) {
      Serial.println("[reader] TXT could not be loaded");
      return false;
    }
  }

  s_totalWords = countWords(s_text);
  repaginate();
  restoreProgress();
  s_open = true;
  Serial.print("[reader] opened ");
  Serial.print(s_isPdf ? "PDF " : (s_isEpub ? "EPUB " : "TXT "));
  Serial.print(book.filename);
  Serial.print(" lines=");
  Serial.println((int)s_lines.size());
  return true;
}

void readerCloseBook() {
  if (!s_open) return;
  saveProgress();
  s_open = false;
  s_text = "";
  s_lines.clear();
  s_chapters.clear();
  s_chapterStartChar.clear();
  g_chapterTitles.clear();
  s_lineOffset = 0;
  Serial.println("[reader] closed, progress saved");
}

void readerDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  s_rowHits.clear();

  if (s_open) {
    s_uploadBtnY = -1;
    // ---- reading page ----
    String topTitle;
    if (s_isEpub && !s_chapters.empty()) {
      topTitle = s_chapters[currentChapterIndex()].title;
    } else {
      topTitle = s_current.title;
    }
    Ui::text(kMargin, Ui::CONTENT_Y + 8, topTitle, 2, true);
    Ui::hline(kMargin, Ui::CONTENT_Y + 44, Ui::W - 2 * kMargin);

    int16_t lineH = 8 * s_fontSize + 4;
    int16_t y = Ui::CONTENT_Y + 52;
    for (int i = 0; i < s_linesPerPage; i++) {
      int idx = s_lineOffset + i;
      if (idx >= (int)s_lines.size()) break;
      Ui::text(kMargin, y + i * lineH, s_lines[idx], s_fontSize);
    }

    // Locked footer: page % + time left on every reading page.
    int pct = readerPagePct();
    int mins = readerMinutesLeft();
    int totalPages = s_linesPerPage > 0
                         ? (((int)s_lines.size() + s_linesPerPage - 1) / s_linesPerPage)
                         : 1;
    if (totalPages < 1) totalPages = 1;
    int pageNo = s_linesPerPage > 0 ? (s_lineOffset / s_linesPerPage) + 1 : 1;
    if (s_lineOffset >= maxLineOffset() && totalPages > 1) pageNo = totalPages;
    if (pageNo > totalPages) pageNo = totalPages;
    int16_t barY = Ui::H - Ui::NAV_BAR_H - 38;
    Ui::progressBar(kMargin, barY, Ui::W - 2 * kMargin, 10, pct / 100.0f);
    String footer = String(pct) + "%  •  " + String(mins) + " min left";
    if (!s_scrollMode) {
      footer += "  •  Page " + String(pageNo) + "/" + String(totalPages);
    }
    Ui::text(kMargin, Ui::H - Ui::NAV_BAR_H - 22, footer, 1);

    bool full = s_fullRefreshPending;
    s_fullRefreshPending = false;
    Ui::refresh(full);
    return;
  }

  // ---- book list ----
  Ui::header("Reader");
  int16_t y = Ui::CONTENT_Y + 52;
  // Upload your own files: opens the local upload page screen
  // (src/book_upload.*). Always shown, card or not — that screen
  // explains the no-SD case.
  s_uploadBtnY = y;
  Ui::button(kMargin, y, Ui::W - 2 * kMargin, 52, "Upload books");
  y += 64;
  if (s_notice.length() > 0) {
    int n = Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin, s_notice, 1);
    y += n * (8 * 1 + 4) + 8;
    s_notice = "";  // shown once
  }
  if (!Store::sdAvailable()) {
    Ui::text(kMargin, y, "No SD card — hosted books only.", 1);
    y += 24;
  }
  if (s_cachedList.empty()) {
    Ui::text(kMargin, y, "No books yet. Tap Upload books above, add", 1);
    y += 24;
    Ui::text(kMargin, y, ".txt / .epub / .pdf files to /books on the TF card,", 1);
    y += 24;
    Ui::text(kMargin, y, "or download a hosted book below.", 1);
    y += 24;
  }
  for (int i = 0; i < (int)s_cachedList.size() && i < kMaxListRows; i++) {
    const ReaderBook &b = s_cachedList[i];
    int16_t rowY = y + i * kRowH;
    if (rowY + kRowH > Ui::H - Ui::NAV_BAR_H) break;
    Ui::rect(kMargin, rowY, Ui::W - 2 * kMargin, kRowH - 8, false);
    Ui::text(kMargin + 8, rowY + 6, b.title, 2, true);
    String sub = b.isEpub ? "EPUB" : (b.isPdf ? "PDF" : "TXT");
    if (b.onCard) {
      sub += "  •  " + String(b.progressPct) + "% read";
    } else {
      sub += "  •  hosted — not on card";
    }
    Ui::text(kMargin + 8, rowY + 30, sub, 1);
    RowHit hit;
    hit.x = kMargin;
    hit.y = rowY;
    hit.w = Ui::W - 2 * kMargin;
    hit.h = kRowH - 8;
    hit.index = i;
    if (!b.onCard) {
      hit.hasDownload = true;
      hit.dlX = Ui::W - kMargin - 128;
      hit.dlY = rowY + 6;
      hit.dlW = 120;
      hit.dlH = 36;
      Ui::button(hit.dlX, hit.dlY, hit.dlW, hit.dlH, "Download");
    }
    s_rowHits.push_back(hit);
  }
  Ui::footerHint("Tap a book to open it, or Upload books to add your own");
  Ui::refresh(false);
}

int readerTap(int16_t x, int16_t y, const Settings &settings) {
  if (s_open) {
    if (s_scrollMode) {
      // Top half = up 2 lines, bottom half = down 2 lines.
      if (y < Ui::H / 2) {
        s_lineOffset -= 2;
      } else {
        s_lineOffset += 2;
      }
      clampOffset();
      return 1;
    }
    // Page mode: left third = back, right third = next.
    if (x < Ui::W / 3) {
      int page = s_linesPerPage > 0 ? s_lineOffset / s_linesPerPage : 0;
      if (page <= 0) return 1;  // already on first page
      s_lineOffset = (page - 1) * s_linesPerPage;
      clampOffset();
      s_turns++;
      if (s_turns % FULL_REFRESH_EVERY_N_TURNS == 0) s_fullRefreshPending = true;
      return 1;
    }
    if (x > 2 * Ui::W / 3) {
      int page = s_linesPerPage > 0 ? s_lineOffset / s_linesPerPage : 0;
      int next = (page + 1) * s_linesPerPage;
      if (next >= (int)s_lines.size() && s_lineOffset >= maxLineOffset()) return 1;
      s_lineOffset = next;
      clampOffset();
      s_turns++;
      if (s_turns % FULL_REFRESH_EVERY_N_TURNS == 0) s_fullRefreshPending = true;
      return 1;
    }
    return 0;  // middle third: unhandled
  }

  // Book list: Upload books button first (caller opens the upload
  // screen), then Download buttons, then the rows themselves.
  if (s_uploadBtnY >= 0 && x >= kMargin && x < Ui::W - kMargin &&
      y >= s_uploadBtnY && y < s_uploadBtnY + 52) {
    return 2;
  }
  for (const auto &hit : s_rowHits) {
    if (hit.hasDownload && x >= hit.dlX && x < hit.dlX + hit.dlW && y >= hit.dlY &&
        y < hit.dlY + hit.dlH) {
      const ReaderBook &b = s_cachedList[hit.index];
      BookInfo info;
      info.title = b.title;
      info.file = b.filename;
      info.url = "";
      for (const auto &h : s_cachedHosted) {
        if (baseName(h.file) == b.filename) {
          info = h;
          break;
        }
      }
      if (info.url.length() == 0) {
        Ui::toast("No download URL for this book");
        return 1;
      }
      if (downloadBook(info)) {
        Ui::toast("Downloaded " + b.title);
        readerListBooks(s_cachedHosted);  // refresh: now on card
      } else {
        Ui::toast("Download failed");
      }
      return 1;
    }
    if (x >= hit.x && x < hit.x + hit.w && y >= hit.y && y < hit.y + hit.h) {
      const ReaderBook &b = s_cachedList[hit.index];
      if (!b.onCard) return 1;  // hosted row: use its Download button
      readerOpenBook(b, settings);
      return 1;
    }
  }
  return 0;
}

bool readerSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                 const Settings &settings) {
  (void)settings;
  if (!s_open) return false;
  int16_t dx = x2 - x1;
  int16_t dy = y2 - y1;
  if (s_scrollMode) {
    if (dy < -kSwipeMinPx) {
      s_lineOffset += 2;  // swipe up = forward 2 lines
    } else if (dy > kSwipeMinPx) {
      s_lineOffset -= 2;  // swipe down = back 2 lines
    } else {
      return false;
    }
    clampOffset();
    return true;
  }
  // Page mode: horizontal swipe, or vertical swipe as page turn.
  if (dx < -kSwipeMinPx || dy < -kSwipeMinPx) {
    int page = s_linesPerPage > 0 ? s_lineOffset / s_linesPerPage : 0;
    int next = (page + 1) * s_linesPerPage;
    if (next >= (int)s_lines.size() && s_lineOffset >= maxLineOffset()) return true;
    s_lineOffset = next;
    clampOffset();
    s_turns++;
    if (s_turns % FULL_REFRESH_EVERY_N_TURNS == 0) s_fullRefreshPending = true;
    return true;
  }
  if (dx > kSwipeMinPx || dy > kSwipeMinPx) {
    int page = s_linesPerPage > 0 ? s_lineOffset / s_linesPerPage : 0;
    if (page <= 0) return true;
    s_lineOffset = (page - 1) * s_linesPerPage;
    clampOffset();
    s_turns++;
    if (s_turns % FULL_REFRESH_EVERY_N_TURNS == 0) s_fullRefreshPending = true;
    return true;
  }
  return false;
}

void readerSetFontSize(uint8_t size) {
  if (size < 1) size = 1;
  if (size > 3) size = 3;
  if (!s_open) {
    s_fontSize = size;
    return;
  }
  int pct = readerPagePct();
  s_fontSize = size;
  repaginate();
  s_lineOffset = (pct * (int)s_lines.size()) / 100;
  clampOffset();
}

bool downloadBook(const BookInfo &book) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[reader] download: WiFi not connected");
    return false;
  }
  if (book.url.length() == 0 || book.file.length() == 0) return false;
  if (!Store::sdAvailable()) {
    Serial.println("[reader] download: no SD card");
    return false;
  }
  SD.mkdir(BOOKS_DIR);
  String target = hostedTargetPath(book);

  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(book.url)) {
    Serial.println("[reader] download: HTTP begin failed");
    return false;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.print("[reader] download: HTTP code ");
    Serial.println(code);
    http.end();
    return false;
  }
  int total = http.getSize();  // -1 if unknown (chunked)
  WiFiClient *stream = http.getStreamPtr();
  File f = SD.open(target, FILE_WRITE);
  if (!f) {
    Serial.println("[reader] download: cannot open SD file");
    http.end();
    return false;
  }

  Ui::clear();
  Ui::header("Downloading");
  Ui::text(kMargin, Ui::CONTENT_Y + 60, book.title, 2, true);
  uint8_t buf[kChunkSize];
  int written = 0;
  int chunks = 0;
  bool ok = true;
  while (http.connected() && (total < 0 || written < total)) {
    size_t avail = stream->available();
    if (avail == 0) {
      delay(10);
      // If the server closed and nothing is left, stop.
      if (!http.connected() && stream->available() == 0) break;
      continue;
    }
    size_t want = avail > kChunkSize ? kChunkSize : avail;
    int n = stream->readBytes(buf, want);
    if (n <= 0) {
      ok = false;
      break;
    }
    if (f.write(buf, n) != (size_t)n) {
      ok = false;
      break;
    }
    written += n;
    chunks++;
    if (total > 0 && chunks % 16 == 0) {
      Ui::progressBar(kMargin, Ui::H / 2, Ui::W - 2 * kMargin, 16,
                      (float)written / (float)total);
      Ui::refresh(false);
    }
  }
  f.close();
  http.end();
  if (!ok || (total > 0 && written != total)) {
    Serial.println("[reader] download: incomplete, removing partial file");
    SD.remove(target);
    return false;
  }
  if (total > 0) {
    Ui::progressBar(kMargin, Ui::H / 2, Ui::W - 2 * kMargin, 16, 1.0f);
    Ui::refresh(false);
  }
  Serial.print("[reader] downloaded ");
  Serial.print(target);
  Serial.print(" bytes=");
  Serial.println(written);
  return true;
}

String readerCurrentTitle() { return s_open ? s_current.title : String(""); }

int readerPagePct() {
  if (!s_open || s_lines.empty()) return 0;
  int total = (int)s_lines.size();
  int consumed = s_lineOffset + s_linesPerPage;
  if (consumed > total) consumed = total;
  if (consumed < 0) consumed = 0;
  return (consumed * 100) / total;
}

int readerMinutesLeft() {
  if (!s_open || s_lines.empty()) return 0;
  int remaining = 0;
  for (int i = s_lineOffset; i < (int)s_lines.size(); i++) {
    remaining += countWords(s_lines[i]);
  }
  // Round up: any words left cost at least a minute of the estimate.
  return (remaining + kReadingWpm - 1) / kReadingWpm;
}

bool readerIsOpen() { return s_open; }

}  // namespace eink
