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
#include <ArduinoJson.h>

#include <algorithm>
#include <cstring>

#include "book_cover.h"
#include "config.h"
#include "inflate.h"
#include "pdf_text.h"
#include "reader_features.h"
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
const char *kLibraryPath = "/books/.library.json";
const char *kAnnotationsDir = "/books/.annotations";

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

// ------------------------------------------------ Apple-Books-style state
enum class RView {
  Library, Reading, Menu, Toc, Bookmarks, Highlights, HighlightPick,
  Search, Keyboard, Appearance, Detail, Shelves, Words, WordDetail
};
RView s_view = RView::Library;
String s_todayKey;                 // set by sketch (readerSetTodayKey)
int s_listPage = 0;                // paging for library + sub-lists
String s_shelfFilter;              // "" = all shelves
String s_detailFilename;           // book shown in Detail view
bool s_detailFromReading = false;

struct LibMeta {
  String filename, title, author, shelf;
  uint8_t status = 0;  // 0 Want, 1 Reading, 2 Finished
  long lastOpened = 0, added = 0;
  int progressPct = 0;
  int estMinutesLeft = -1;
};
std::vector<LibMeta> s_metas;
std::vector<String> s_shelves;
std::vector<String> s_savedWords;
struct StatDay { String date; int minutes = 0; int pages = 0; };
std::vector<StatDay> s_stats;
long s_counter = 0;                // monotonic last-opened/added counter
bool s_libLoaded = false;
String s_continueFilename;         // Continue Reading book

std::vector<readerfeat::Bookmark> s_bookmarks;
std::vector<readerfeat::Highlight> s_highlights;
std::vector<readerfeat::TocEntry> s_toc;
String s_epubAuthor;
bool s_epubHasCover = false;
String s_epubCoverPath;  // ZIP entry of embedded cover, "" = none
int s_rulerLine = 0;     // reading-ruler line within the page
std::vector<readerfeat::NavEntry> s_epubNav;       // NCX/nav entries
std::vector<String> s_spinePaths;                  // resolved spine paths
std::vector<int> s_spineCharOffsets;               // parallel to above

String s_searchQuery;
std::vector<readerfeat::SearchHit> s_searchHits;
int s_searchIdx = -1;

String s_kbText, s_kbTitle;
int s_kbPurpose = 0;  // 0 search, 1 highlight note, 2 new shelf, 3 word
String s_pendingHighlight;
int s_pendingHighlightOffset = 0;
String s_wordDetail;
bool s_wordFromReading = false;

uint32_t s_openMillis = 0;   // session start / last stats flush
int s_sessionPages = 0;      // page turns since last stats flush
int16_t s_availW = 492;  // text column width, set by repaginate()
std::vector<int> s_lineCharOffsets;  // char offset per wrapped line

struct Hit { int16_t x, y, w, h; int id; int index; };
std::vector<Hit> s_hits;
enum HitId {
  HIT_NONE = 0, HIT_UPLOAD, HIT_BOOK, HIT_BOOK_INFO, HIT_CONTINUE,
  HIT_VIEW_TOGGLE, HIT_SORT, HIT_FILTER, HIT_SHELVES, HIT_WORDS,
  HIT_SHELF_CHIP, HIT_PAGE_PREV, HIT_PAGE_NEXT,
  HIT_MENU_ITEM, HIT_TOC_ITEM, HIT_BOOKMARK_ITEM, HIT_BOOKMARK_DEL,
  HIT_ADD_BOOKMARK, HIT_HIGHLIGHT_ITEM, HIT_HIGHLIGHT_DEL,
  HIT_EXPORT, HIT_SEARCH_ITEM, HIT_SEARCH_NEW, HIT_SEARCH_PREV,
  HIT_SEARCH_NEXT, HIT_KEY, HIT_KB_DONE, HIT_KB_SKIP, HIT_KB_BACK,
  HIT_APPEAR_ROW, HIT_DETAIL_OPEN, HIT_DETAIL_STATUS, HIT_DETAIL_SHELF,
  HIT_DETAIL_EXPORT, HIT_SHELF_ITEM, HIT_SHELF_NEW, HIT_SHELF_DEL,
  HIT_WORD_ITEM, HIT_WORD_SAVE, HIT_WORD_TYPE, HIT_BACK_ROW
};
void addHit(int16_t x, int16_t y, int16_t w, int16_t h, int id, int index = -1) {
  s_hits.push_back(Hit{x, y, w, h, id, index});
}
const Hit *findHit(int16_t x, int16_t y) {
  // Reverse order: later-drawn (topmost) hits win overlaps.
  for (int i = (int)s_hits.size() - 1; i >= 0; i--) {
    const Hit &h = s_hits[i];
    if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) return &h;
  }
  return nullptr;
}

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

uint32_t fnvHash(const String &s) {
  uint32_t h = 2166136261u;
  for (int i = 0; i < (int)s.length(); i++) {
    h ^= (uint8_t)s[i];
    h *= 16777619u;
  }
  return h;
}
// NVS keys cap at 15 chars and Store::saveGame prefixes "game_",
// so the progress key is a hash: "game_rp<8 hex>" is exactly 15.
// (The old "reader:<filename>" key overflowed and never saved
// for real filenames; reads fall back to it just in case.)
String progressKey(const String &filename) {
  char buf[16];
  snprintf(buf, sizeof(buf), "rp%08lx", (unsigned long)fnvHash(filename));
  return String(buf);
}
String loadProgressRaw(const String &filename) {
  String raw = Store::loadGame(progressKey(filename));
  if (raw.length() == 0) raw = Store::loadGame("reader:" + filename);
  return raw;
}

int savedProgressPct(const String &filename) {
  String raw = loadProgressRaw(filename);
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

// ------------------------------------------------ appearance helpers
int16_t marginPx() {
  return s_settings.readerMargin == 0 ? 8
         : s_settings.readerMargin >= 2 ? 48 : 24;
}
int16_t lineHeightPx() {
  // Serif/Mono glyphs are 21px tall at Medium (vs Sans 14px),
  // so their line box is taller at every size.
  int16_t base = (s_settings.readerFontFamily == 0 ? 8 : 11) * s_fontSize;
  int16_t h = base + (s_settings.readerLineSpacing == 0 ? 1
                      : s_settings.readerLineSpacing >= 2 ? 10 : 5);
  if (s_settings.readerDyslexiaPreset) h += 4;
  return h;
}
// Dyslexia preset spacing (px): extra after every letter and
// after every space. Applies in every font family; bold is the
// 1px offset Ui draws.
int16_t letterExtraPx() {
  return s_settings.readerDyslexiaPreset ? (int16_t)s_fontSize : 0;
}
int16_t wordExtraPx() {
  return s_settings.readerDyslexiaPreset ? (int16_t)(3 * s_fontSize) : 0;
}
String statusLabel(uint8_t st) {
  return st == 2 ? "Finished" : st == 1 ? "Reading" : "Want to Read";
}
String truncStr(const String &in, int maxChars) {
  if ((int)in.length() <= maxChars) return in;
  if (maxChars < 4) return in.substring(0, maxChars);
  return in.substring(0, maxChars - 3) + "...";
}

// Pixel width of a word/line in the current Reader font.
int16_t readerWidth(const String &text) {
  return Ui::readerTextWidth(text, s_fontSize,
                             s_settings.readerFontFamily,
                             letterExtraPx(), wordExtraPx());
}

// Longest prefix of `word` (in bytes, never splitting a UTF-8
// sequence) that fits availW; at least one codepoint.
int fitPrefixBytes(const String &word, int16_t availW) {
  int len = (int)word.length();
  int best = 0;
  int i = 0;
  while (i < len) {
    uint8_t c = (uint8_t)word[i];
    int step = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + step > len) step = len - i;
    if (readerWidth(word.substring(0, i + step)) > availW && best > 0)
      break;
    i += step;
    best = i;
  }
  return best > 0 ? best : len;
}

// Wrap one paragraph into lines that fit availW pixels in the
// current font family/size (proportional Serif included), by
// words; long words are hard-split. Appends to `out`.
void wrapParagraph(const String &para, int16_t availW,
                   std::vector<String> &out,
                   std::vector<int> &outOffsets, int paraCharStart) {
  if (para.length() == 0) {
    out.push_back("");
    outOffsets.push_back(paraCharStart);
    return;
  }
  String line;
  int lineStart = 0;  // index in para of first word on current line
  int start = 0;
  int len = para.length();
  while (start < len) {
    while (start < len && para[start] == ' ') start++;
    if (start >= len) break;
    int end = para.indexOf(' ', start);
    if (end < 0) end = len;
    String word = para.substring(start, end);
    int wordStart = start;
    while (readerWidth(word) > availW) {
      if (line.length() > 0) {
        out.push_back(line);
        outOffsets.push_back(paraCharStart + lineStart);
        line = "";
      }
      int cut = fitPrefixBytes(word, availW);
      out.push_back(word.substring(0, cut));
      outOffsets.push_back(paraCharStart + wordStart);
      word = word.substring(cut);
      wordStart += cut;
      if (word.length() == 0) break;
    }
    if (word.length() == 0) { start = end + 1; continue; }
    if (line.length() == 0) {
      line = word;
      lineStart = wordStart;
    } else if (readerWidth(line + " " + word) <= availW) {
      line += " ";
      line += word;
    } else {
      out.push_back(line);
      outOffsets.push_back(paraCharStart + lineStart);
      line = word;
      lineStart = wordStart;
    }
    start = end + 1;
  }
  if (line.length() > 0 || out.empty()) {
    out.push_back(line);
    outOffsets.push_back(paraCharStart + lineStart);
  }
}

// Chapter titles in load order; repaginate() pairs them with start lines.
std::vector<String> g_chapterTitles;

void repaginate() {
  uint8_t size = s_fontSize < 1 ? 1 : (s_fontSize > 3 ? 3 : s_fontSize);
  int16_t lineH = lineHeightPx();
  // Title row (~44 px) + bottom % / time-left row (~40 px).
  int availH = Ui::CONTENT_H - 44 - 40;
  s_linesPerPage = availH / lineH;
  if (s_linesPerPage < 1) s_linesPerPage = 1;

  (void)size;
  // Lines wrap to the pixel width of the chosen font family.
  int16_t availW = Ui::W - 2 * marginPx();
  if (availW < 40) availW = 40;
  s_availW = availW;

  s_lines.clear();
  s_lineCharOffsets.clear();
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
    wrapParagraph(para, availW, s_lines, s_lineCharOffsets, charPos);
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

int currentCharOffset() {
  if (s_lineOffset >= 0 && s_lineOffset < (int)s_lineCharOffsets.size())
    return s_lineCharOffsets[s_lineOffset];
  return 0;
}
int lineForCharOffset(int off) {
  int line = 0;
  for (int i = 0; i < (int)s_lineCharOffsets.size(); i++) {
    if (s_lineCharOffsets[i] <= off) line = i;
    else break;
  }
  return line;
}
void jumpToCharOffset(int off) {
  int line = lineForCharOffset(off);
  if (s_scrollMode) {
    s_lineOffset = line;
  } else {
    int page = s_linesPerPage > 0 ? line / s_linesPerPage : 0;
    s_lineOffset = page * s_linesPerPage;
  }
  clampOffset();
}
// Paragraph (blank-line delimited block) containing a char offset.
// If the block is huge (no blank lines in the source), fall back to
// the single line block around the offset so a highlight stays sane.
String paragraphAt(int off, int &paraStart) {
  int len = (int)s_text.length();
  if (off < 0) off = 0;
  if (off > len) off = len;
  int start = 0;
  int search = off;
  while (search > 0) {
    int idx = s_text.lastIndexOf("\n\n", search - 1);
    if (idx < 0) { start = 0; break; }
    start = idx + 2;
    break;
  }
  int end = s_text.indexOf("\n\n", off);
  if (end < 0) end = len;
  if (end - start > 1200) {
    int ls = off > 0 ? s_text.lastIndexOf('\n', off - 1) : -1;
    start = ls < 0 ? 0 : ls + 1;
    int le = s_text.indexOf('\n', off);
    end = le < 0 ? len : le;
  }
  paraStart = start;
  String para = s_text.substring(start, end);
  para.replace("\n", " ");
  para.trim();
  if ((int)para.length() > 600) para = para.substring(0, 600);
  return para;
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


bool inflateAppendToBytes(void *ctx, const uint8_t *buf, size_t len) {
  auto *out = (std::vector<uint8_t> *)ctx;
  out->insert(out->end(), buf, buf + len);
  return true;
}

// Binary variant of readEntry for embedded cover images.
EntryResult readEntryBytes(File &f, const ZipEntry &e,
                           std::vector<uint8_t> &out, uint32_t maxBytes) {
  if (e.method != 0 && e.method != 8) return ENTRY_UNSUPPORTED;
  if (e.uncompSize > maxBytes) return ENTRY_ERROR;
  f.seek(e.localOffset);
  uint8_t sig[4];
  if (f.read(sig, 4) != 4) return ENTRY_ERROR;
  if (!(sig[0] == 'P' && sig[1] == 'K' && sig[2] == 0x03 && sig[3] == 0x04))
    return ENTRY_ERROR;
  f.seek(f.position() + 22);
  uint16_t nameLen = readU16(f);
  uint16_t extraLen = readU16(f);
  f.seek(e.localOffset + 30 + nameLen + extraLen);
  out.clear();
  out.reserve(e.uncompSize);
  if (e.method == 0) {
    uint8_t buf[kChunkSize];
    uint32_t remaining = e.compSize;
    while (remaining > 0) {
      uint32_t want = remaining > kChunkSize ? kChunkSize : remaining;
      int n = f.read(buf, want);
      if (n <= 0) return ENTRY_ERROR;
      out.insert(out.end(), buf, buf + n);
      remaining -= n;
    }
    return ENTRY_OK;
  }
  InflateFileSource src{&f, e.compSize};
  InflateSource source{inflateReadFromFile, &src};
  InflateSink sink{inflateAppendToBytes, &out};
  if (!inflateRaw(source, sink, e.uncompSize, maxBytes)) return ENTRY_ERROR;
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


// ZIP entry path of the EPUB's embedded cover image, "" if none.
// EPUB3: manifest item with properties="cover-image". EPUB2:
// <meta name="cover" content="<manifest-id>"/>. Fallback: an
// image item whose id/href mentions "cover".
String coverEntryFromOpf(const String &opfXml, const String &opfDir) {
  String coverId;
  int pos = 0;
  while (true) {
    int it = opfXml.indexOf("<meta ", pos);
    if (it < 0) break;
    int gt = opfXml.indexOf('>', it);
    if (gt < 0) break;
    String tag = opfXml.substring(it, gt + 1);
    if (xmlAttr(tag, "name") == "cover") coverId = xmlAttr(tag, "content");
    pos = gt + 1;
  }
  String fallback;
  pos = 0;
  while (true) {
    int it = opfXml.indexOf("<item ", pos);
    if (it < 0) break;
    int gt = opfXml.indexOf('>', it);
    if (gt < 0) break;
    String tag = opfXml.substring(it, gt + 1);
    String id = xmlAttr(tag, "id");
    String href = xmlAttr(tag, "href");
    String mediaType = xmlAttr(tag, "media-type");
    String properties = xmlAttr(tag, "properties");
    if (href.length() > 0) {
      if (properties.indexOf("cover-image") >= 0 ||
          (coverId.length() > 0 && id == coverId)) {
        return resolveEntryPath(opfDir, href);
      }
      String lowId = id; lowId.toLowerCase();
      String lowHref = href; lowHref.toLowerCase();
      if (fallback.length() == 0 && mediaType.startsWith("image/") &&
          (lowId.indexOf("cover") >= 0 || lowHref.indexOf("cover") >= 0)) {
        fallback = resolveEntryPath(opfDir, href);
      }
    }
    pos = gt + 1;
  }
  return fallback;
}

// First list/open of an EPUB: extract + decode its embedded
// cover into /books/.covers/. No-op if a cover (chosen or
// cached) exists or a .none marker says don't retry. Failure
// (PNG, corrupt, oversize) marks none; placeholder remains.
void maybeExtractEmbeddedCover(const String &bookFilename,
                               const String &epubPath,
                               const String &coverEntryPath) {
  if (coverEntryPath.length() == 0) return;
  if (coverExists(bookFilename) || coverMarkedNone(bookFilename)) return;
  File f = SD.open(epubPath, FILE_READ);
  if (!f) return;
  std::vector<ZipEntry> entries;
  bool ok = false;
  if (parseCentralDirectory(f, entries)) {
    const ZipEntry *entry = findEntry(entries, coverEntryPath);
    if (entry) {
      std::vector<uint8_t> bytes;
      if (readEntryBytes(f, *entry, bytes, 3u * 1024 * 1024) == ENTRY_OK) {
        ok = coverSaveFromImage(bookFilename, bytes.data(), bytes.size());
      }
    }
  }
  f.close();
  if (!ok) coverMarkNone(bookFilename);
}

enum EpubResult { EPUB_OK, EPUB_UNSUPPORTED, EPUB_ERROR };

// Load an EPUB into plain text + chapter titles. STORED and DEFLATED
// entries open; an entry in any other compression method ->
// EPUB_UNSUPPORTED.
EpubResult loadEpub(const String &path, String &fullText) {
  fullText = "";
  g_chapterTitles.clear();
  s_chapterStartChar.clear();
  s_epubAuthor = "";
  s_epubHasCover = false;
  s_epubCoverPath = "";
  s_epubNav.clear();
  s_spinePaths.clear();
  s_spineCharOffsets.clear();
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

  // Dublin Core author + embedded cover entry (decoded/cached
  // by maybeExtractEmbeddedCover, see book_cover.h).
  s_epubAuthor = xmlElementText(opfXml, "<dc:creator>", "</dc:creator>");
  decodeEntities(s_epubAuthor);
  s_epubAuthor.trim();
  s_epubCoverPath = coverEntryFromOpf(opfXml, opfDir);
  s_epubHasCover = s_epubCoverPath.length() > 0;

  // Manifest: id -> href, all items (spine uses XHTML; TOC uses
  // the NCX/nav item; cover detection uses properties).
  struct ManifestItem {
    String id;
    String href;
    String mediaType;
    String properties;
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
    mi.mediaType = xmlAttr(tag, "media-type");
    mi.properties = xmlAttr(tag, "properties");
    if (mi.properties.indexOf("cover-image") >= 0) s_epubHasCover = true;
    if (mi.id.length() > 0 && mi.href.length() > 0) manifest.push_back(mi);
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
      if (mi.id == idref &&
          (mi.mediaType == "application/xhtml+xml" ||
           mi.mediaType == "text/html")) {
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
    s_spinePaths.push_back(entryPath);
    s_spineCharOffsets.push_back(fullText.length());
    fullText += text;
  }

  // Table of contents: EPUB3 nav document preferred, else NCX.
  for (int pass = 0; pass < 2 && s_epubNav.empty(); pass++) {
    for (const auto &mi : manifest) {
      bool isNav = mi.properties.indexOf("nav") >= 0;
      bool isNcx = mi.mediaType == "application/x-dtbncx+xml";
      if ((pass == 0 && !isNav) || (pass == 1 && !isNcx)) continue;
      const ZipEntry *tocEntry =
          findEntry(entries, resolveEntryPath(opfDir, mi.href));
      if (!tocEntry) continue;
      String tocXml;
      if (readEntry(f, *tocEntry, tocXml) != ENTRY_OK) continue;
      s_epubNav = isNav ? readerfeat::parseEpubNav(
                              std::string(tocXml.c_str()))
                        : readerfeat::parseEpubNcx(
                              std::string(tocXml.c_str()));
      // Nav hrefs are relative to the nav/NCX file's directory;
      // normalise to ZIP entry paths for spine matching.
      String tocDir = opfDir;
      String tocPath = resolveEntryPath(opfDir, mi.href);
      int tsl = tocPath.lastIndexOf('/');
      if (tsl > 0) tocDir = tocPath.substring(0, tsl);
      for (auto &ne : s_epubNav)
        ne.src = std::string(
            resolveEntryPath(tocDir, String(ne.src.c_str())).c_str());
      break;
    }
  }
  f.close();
  if (fullText.length() == 0) return EPUB_ERROR;
  return EPUB_OK;
}

// Best-effort EPUB metadata for the library: dc:title, dc:creator,
// and the embedded cover entry path ("" = none declared).
// Empty title = unparseable, caller uses filename.
String epubMetaFromFile(const String &path, String &authorOut,
                        String &coverEntryOut) {
  authorOut = "";
  coverEntryOut = "";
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
  authorOut = xmlElementText(opfXml, "<dc:creator>", "</dc:creator>");
  decodeEntities(authorOut);
  authorOut.trim();
  String opfDir = "";
  int slash = opfPath.lastIndexOf('/');
  if (slash > 0) opfDir = opfPath.substring(0, slash);
  coverEntryOut = coverEntryFromOpf(opfXml, opfDir);
  return title;
}

// ------------------------------------------------ library persistence
// /books/.library.json on SD, NVS ("readerlib") fallback. Holds
// per-book meta, shelves, saved words, daily reading stats and the
// monotonic last-opened counter. Annotations live per book in
// /books/.annotations/<stem>.json (NVS hash-key fallback).
String annotationsPath(const String &filename) {
  return String(kAnnotationsDir) + "/" + stripExtension(filename) + ".json";
}
String annotationsNvsKey(const String &filename) {
  char buf[16];
  snprintf(buf, sizeof(buf), "ra%08lx", (unsigned long)fnvHash(filename));
  return String(buf);
}
bool writeTextFile(const String &path, const String &content) {
  if (!Store::sdAvailable()) return false;
  SD.mkdir(BOOKS_DIR);
  File f = SD.open(path, FILE_WRITE);
  if (!f) return false;
  f.print(content);
  f.close();
  return true;
}
String readTextFile(const String &path) {
  if (!Store::sdAvailable()) return "";
  File f = SD.open(path, FILE_READ);
  if (!f) return "";
  String raw = f.readString();
  f.close();
  return raw;
}

LibMeta *findMeta(const String &filename) {
  for (auto &m : s_metas)
    if (m.filename == filename) return &m;
  return nullptr;
}
LibMeta &metaFor(const String &filename) {
  LibMeta *m = findMeta(filename);
  if (m) return *m;
  LibMeta nm;
  nm.filename = filename;
  nm.added = ++s_counter;
  s_metas.push_back(nm);
  return s_metas.back();
}

void saveLibrary() {
  JsonDocument doc;
  doc["counter"] = s_counter;
  doc["continue"] = s_continueFilename;
  JsonArray books = doc["books"].to<JsonArray>();
  for (const auto &m : s_metas) {
    JsonObject o = books.add<JsonObject>();
    o["file"] = m.filename;
    o["title"] = m.title;
    o["author"] = m.author;
    o["shelf"] = m.shelf;
    o["status"] = m.status;
    o["lastOpened"] = m.lastOpened;
    o["added"] = m.added;
    o["pct"] = m.progressPct;
    o["minLeft"] = m.estMinutesLeft;
  }
  JsonArray shelves = doc["shelves"].to<JsonArray>();
  for (const auto &sh : s_shelves) shelves.add(sh);
  JsonArray words = doc["savedWords"].to<JsonArray>();
  for (const auto &w : s_savedWords) words.add(w);
  JsonArray stats = doc["stats"].to<JsonArray>();
  for (const auto &d : s_stats) {
    JsonObject o = stats.add<JsonObject>();
    o["date"] = d.date;
    o["minutes"] = d.minutes;
    o["pages"] = d.pages;
  }
  String out;
  serializeJson(doc, out);
  if (!writeTextFile(kLibraryPath, out)) Store::saveJson("readerlib", out);
}

void loadLibrary(bool force = false) {
  if (s_libLoaded && !force) return;
  s_libLoaded = true;
  String raw = readTextFile(kLibraryPath);
  if (raw.length() == 0) raw = Store::loadJson("readerlib", "");
  if (raw.length() == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return;
  s_counter = doc["counter"] | 0L;
  s_continueFilename = doc["continue"] | "";
  s_metas.clear();
  for (JsonObject o : doc["books"].as<JsonArray>()) {
    LibMeta m;
    m.filename = o["file"] | "";
    if (m.filename.length() == 0) continue;
    m.title = o["title"] | "";
    m.author = o["author"] | "";
    m.shelf = o["shelf"] | "";
    m.status = o["status"] | 0;
    m.lastOpened = o["lastOpened"] | 0L;
    m.added = o["added"] | 0L;
    m.progressPct = o["pct"] | 0;
    m.estMinutesLeft = o["minLeft"] | -1;
    s_metas.push_back(m);
  }
  s_shelves.clear();
  for (JsonVariant v : doc["shelves"].as<JsonArray>()) {
    String sh = v | "";
    if (sh.length() > 0) s_shelves.push_back(sh);
  }
  s_savedWords.clear();
  for (JsonVariant v : doc["savedWords"].as<JsonArray>()) {
    String w = v | "";
    if (w.length() > 0) s_savedWords.push_back(w);
  }
  s_stats.clear();
  for (JsonObject o : doc["stats"].as<JsonArray>()) {
    StatDay d;
    d.date = o["date"] | "";
    d.minutes = o["minutes"] | 0;
    d.pages = o["pages"] | 0;
    if (d.date.length() > 0) s_stats.push_back(d);
  }
}

void saveAnnotations() {
  if (s_current.filename.length() == 0) return;
  JsonDocument doc;
  JsonArray marks = doc["bookmarks"].to<JsonArray>();
  for (const auto &b : s_bookmarks) {
    JsonObject o = marks.add<JsonObject>();
    o["off"] = (long)b.charOffset;
    o["pct"] = b.pct;
    o["snippet"] = b.snippet.c_str();
  }
  JsonArray hls = doc["highlights"].to<JsonArray>();
  for (const auto &h : s_highlights) {
    JsonObject o = hls.add<JsonObject>();
    o["off"] = (long)h.charOffset;
    o["text"] = h.text.c_str();
    o["note"] = h.note.c_str();
  }
  String out;
  serializeJson(doc, out);
  SD.mkdir(BOOKS_DIR);
  SD.mkdir(kAnnotationsDir);
  if (!writeTextFile(annotationsPath(s_current.filename), out))
    Store::saveJson(annotationsNvsKey(s_current.filename).c_str(), out);
}

void loadAnnotations(const String &filename) {
  s_bookmarks.clear();
  s_highlights.clear();
  String raw = readTextFile(annotationsPath(filename));
  if (raw.length() == 0)
    raw = Store::loadJson(annotationsNvsKey(filename).c_str(), "");
  if (raw.length() == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return;
  for (JsonObject o : doc["bookmarks"].as<JsonArray>()) {
    readerfeat::Bookmark b;
    b.charOffset = (size_t)(o["off"] | 0L);
    b.pct = o["pct"] | 0;
    b.snippet = o["snippet"] | "";
    s_bookmarks.push_back(b);
  }
  for (JsonObject o : doc["highlights"].as<JsonArray>()) {
    readerfeat::Highlight h;
    h.charOffset = (size_t)(o["off"] | 0L);
    h.text = o["text"] | "";
    h.note = o["note"] | "";
    if (h.text.length() > 0) s_highlights.push_back(h);
  }
}

// Export highlights + bookmarks as plain text next to the books.
String exportAnnotations(const ReaderBook &book,
                         const std::vector<readerfeat::Highlight> &hls,
                         const std::vector<readerfeat::Bookmark> &marks) {
  std::string body = readerfeat::exportHighlights(
      std::string(book.title.c_str()), hls, marks);
  String path = String(BOOKS_DIR) + "/" + stripExtension(book.filename) +
                "-highlights.txt";
  if (writeTextFile(path, String(body.c_str()))) return path;
  return "";
}

// ------------------------------------------------ reading stats / goals
StatDay &statFor(const String &date) {
  for (auto &d : s_stats)
    if (d.date == date) return d;
  StatDay nd;
  nd.date = date;
  s_stats.push_back(nd);
  return s_stats.back();
}
StatDay todayStat() {
  for (const auto &d : s_stats)
    if (d.date == s_todayKey) return d;
  return StatDay{s_todayKey, 0, 0};
}
int readingStreakDays() {
  std::vector<readerfeat::DayStat> days;
  for (const auto &d : s_stats)
    days.push_back(readerfeat::DayStat{std::string(d.date.c_str()),
                                       d.minutes, d.pages});
  return readerfeat::readingStreak(days, std::string(s_todayKey.c_str()));
}
// Flush elapsed session time + page turns into today's stats.
void flushReadingStats() {
  if (!s_open || s_todayKey.length() == 0) return;
  uint32_t now = millis();
  uint32_t elapsedSec = (now - s_openMillis) / 1000;
  int minutes = (int)(elapsedSec / 60);
  if (minutes == 0 && s_sessionPages == 0) return;
  StatDay &d = statFor(s_todayKey);
  d.minutes += minutes;
  d.pages += s_sessionPages;
  s_sessionPages = 0;
  s_openMillis += (uint32_t)minutes * 60000;
  saveLibrary();
}
void notePageTurn() {
  s_sessionPages++;
  s_turns++;
  if (s_turns % FULL_REFRESH_EVERY_N_TURNS == 0) s_fullRefreshPending = true;
  if (s_settings.readerPageAnim == 1) Ui::flashBlack(80);
  // Auto-Finished at the end of the book.
  if (readerPagePct() >= 99) {
    loadLibrary();
    LibMeta &m = metaFor(s_current.filename);
    if (m.status != 2) {
      m.status = 2;
      saveLibrary();
    }
  }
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
  String raw = loadProgressRaw(s_current.filename);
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

// ------------------------------------------------ sub-screen drawing
int16_t s_readingTextY = 0;
int16_t s_readingLineH = 20;

void buildToc() {
  s_toc.clear();
  std::string text(s_text.c_str());
  if (!s_epubNav.empty()) {
    for (const auto &ne : s_epubNav) {
      for (int i = 0; i < (int)s_spinePaths.size(); i++) {
        if (s_spinePaths[i] == String(ne.src.c_str())) {
          bool dup = false;
          for (const auto &t : s_toc)
            if ((int)t.charOffset == s_spineCharOffsets[i]) dup = true;
          if (!dup)
            s_toc.push_back(readerfeat::TocEntry{
                ne.title, (size_t)s_spineCharOffsets[i]});
          break;
        }
      }
    }
    if (s_toc.size() < 2) s_toc.clear();
  }
  if (s_toc.empty() && s_chapters.size() > 1) {
    for (int i = 0; i < (int)s_chapters.size(); i++) {
      int off = i < (int)s_chapterStartChar.size() ? s_chapterStartChar[i] : 0;
      String t = s_chapters[i].title;
      if (t.length() == 0) t = "Chapter " + String(i + 1);
      s_toc.push_back(readerfeat::TocEntry{std::string(t.c_str()),
                                           (size_t)(off < 0 ? 0 : off)});
    }
  }
  if (s_toc.empty()) {
    auto headings = readerfeat::tocFromHeadings(text);
    if (headings.size() >= 2) s_toc = headings;
  }
  if (s_toc.empty()) s_toc = readerfeat::tocFallback(text, 10);
  if (!s_toc.empty() && s_toc[0].charOffset > 500) {
    s_toc.insert(s_toc.begin(),
                 readerfeat::TocEntry{"Beginning", 0});
  }
}

// Indices into s_cachedList after sort (already applied) + filter.
std::vector<int> displayBookIndices() {
  std::vector<readerfeat::BookMeta> metas;
  for (const auto &b : s_cachedList) {
    readerfeat::BookMeta m;
    m.filename = b.filename.c_str();
    m.title = b.title.c_str();
    m.author = b.author.c_str();
    m.shelf = b.shelf.c_str();
    m.status = (readerfeat::BookStatus)b.status;
    m.lastOpened = b.lastOpened;
    m.added = b.added;
    m.progressPct = b.progressPct;
    m.onCard = b.onCard;
    metas.push_back(m);
  }
  auto idx = readerfeat::filterBookMetas(
      metas, s_settings.libraryFilter, std::string(s_shelfFilter.c_str()));
  std::vector<int> out;
  for (size_t i : idx) out.push_back((int)i);
  return out;
}

const ReaderBook *findBook(const String &filename) {
  for (const auto &b : s_cachedList)
    if (b.filename == filename) return &b;
  return nullptr;
}

void drawCoverPlaceholder(int16_t x, int16_t y, int16_t w, int16_t h,
                          const ReaderBook &b, bool big) {
  // Grayscale placeholder cover: grey block, initials, title lines.
  // Used when no chosen/embedded cover image is cached.
  Ui::greyRect(x, y, w, h, b.hasCoverMeta ? 10 : 12);
  Ui::rect(x, y, w, h, false);
  std::string ini = readerfeat::initials(std::string(b.title.c_str()),
                                         std::string(b.author.c_str()));
  Ui::textCentered(x, y + h / 2 - (big ? 24 : 12), w, String(ini.c_str()),
                   big ? 3 : 2, true);
  if (big) {
    Ui::textWrapped(x + 8, y + h - 64, w - 16, truncStr(b.title, 42), 1);
    if (b.author.length() > 0)
      Ui::textWrapped(x + 8, y + h - 28, w - 16, truncStr(b.author, 28), 1);
  }
}

// Real cover if cached (chosen picture or embedded EPUB cover),
// else the initials placeholder.
void drawCover(int16_t x, int16_t y, int16_t w, int16_t h,
               const ReaderBook &b, bool big) {
  if (b.onCard && coverDraw(x, y, w, h, b.filename)) return;
  drawCoverPlaceholder(x, y, w, h, b, big);
}

String bookSubLine(const ReaderBook &b) {
  String sub = b.isEpub ? "EPUB" : (b.isPdf ? "PDF" : "TXT");
  sub += "  •  " + statusLabel(b.status);
  if (b.shelf.length() > 0) sub += "  •  " + b.shelf;
  if (!b.onCard) sub += "  •  hosted";
  return sub;
}
String progressLine(const ReaderBook &b) {
  String s = String(b.progressPct) + "% read";
  if (b.estMinutesLeft >= 0 && b.status != 2)
    s += "  •  ~" + String(b.estMinutesLeft) + " min left";
  if (b.status == 2) s += "  •  Finished";
  return s;
}

void drawPageNav(int16_t y, int page, int pages) {
  if (pages <= 1) return;
  Ui::button(kMargin, y, 120, 40, "< Prev", page > 0);
  addHit(kMargin, y, 120, 40, HIT_PAGE_PREV);
  Ui::textCentered(0, y + 10, Ui::W,
                   "Page " + String(page + 1) + "/" + String(pages), 1);
  Ui::button(Ui::W - kMargin - 120, y, 120, 40, "Next >", page < pages - 1);
  addHit(Ui::W - kMargin - 120, y, 120, 40, HIT_PAGE_NEXT);
}

void drawLibrary() {
  Ui::header("Library");
  int16_t y = Ui::CONTENT_Y + 52;
  // Reading goal header.
  StatDay today = todayStat();
  int goal = s_settings.readingGoalMin > 0 ? s_settings.readingGoalMin : 20;
  String stats = "Today " + String(today.minutes) + "/" + String(goal) +
                 " min  •  " + String(today.pages) + " pages  •  " +
                 String(readingStreakDays()) + " day streak";
  Ui::text(kMargin, y, stats, 1, true);
  y += 20;
  Ui::progressBar(kMargin, y, Ui::W - 2 * kMargin, 8,
                  goal > 0 ? (float)today.minutes / (float)goal : 0);
  y += 16;
  if (s_notice.length() > 0) {
    int n = Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin, s_notice, 1);
    y += n * 12 + 6;
    s_notice = "";
  }
  if (!Store::sdAvailable()) {
    Ui::text(kMargin, y, "No SD card — hosted books only.", 1);
    y += 20;
  }

  // Continue Reading card.
  const ReaderBook *cont = findBook(s_continueFilename);
  if (cont && cont->onCard && cont->status != 2) {
    Ui::text(kMargin, y, "Continue Reading", 2, true);
    y += 28;
    Ui::rect(kMargin, y, Ui::W - 2 * kMargin, 84, false);
    drawCover(kMargin + 8, y + 8, 48, 68, *cont, false);
    Ui::text(kMargin + 68, y + 8, truncStr(cont->title, 30), 2, true);
    if (cont->author.length() > 0)
      Ui::text(kMargin + 68, y + 32, truncStr(cont->author, 36), 1);
    Ui::progressBar(kMargin + 68, y + 52, Ui::W - kMargin - 68 - 64, 8,
                    cont->progressPct / 100.0f);
    Ui::text(kMargin + 68, y + 64, progressLine(*cont), 1);
    Ui::text(Ui::W - kMargin - 36, y + 28, ">", 3, true);
    addHit(kMargin, y, Ui::W - 2 * kMargin - 52, 84, HIT_CONTINUE);
    addHit(Ui::W - kMargin - 52, y, 52, 84, HIT_BOOK_INFO,
           (int)(cont - &s_cachedList[0]));
    y += 96;
  }

  // Controls row 1: Upload / view / sort / filter.
  const int16_t btnW = (Ui::W - 2 * kMargin - 18) / 4;
  auto ctrlBtn = [&](int col, const String &label, int id) {
    int16_t bx = kMargin + col * (btnW + 6);
    Ui::button(bx, y, btnW, 44, label);
    addHit(bx, y, btnW, 44, id);
  };
  ctrlBtn(0, "Upload", HIT_UPLOAD);
  s_uploadBtnY = y;
  ctrlBtn(1, s_settings.libraryCoverView ? "List" : "Covers", HIT_VIEW_TOGGLE);
  String sortLabel = s_settings.librarySort == 1 ? "Sort: Recent"
                     : s_settings.librarySort == 2 ? "Sort: Added"
                                                   : "Sort: Title";
  ctrlBtn(2, sortLabel, HIT_SORT);
  String filterLabel = s_settings.libraryFilter == 1 ? "Reading"
                       : s_settings.libraryFilter == 2 ? "Finished"
                       : s_settings.libraryFilter == 3 ? "Want"
                                                       : "All books";
  ctrlBtn(3, filterLabel, HIT_FILTER);
  y += 52;
  // Controls row 2: Shelves / Saved words / shelf chips.
  Ui::button(kMargin, y, btnW, 40, "Shelves");
  addHit(kMargin, y, btnW, 40, HIT_SHELVES);
  Ui::button(kMargin + btnW + 6, y, btnW, 40, "Words");
  addHit(kMargin + btnW + 6, y, btnW, 40, HIT_WORDS);
  if (!s_shelves.empty()) {
    int16_t cx = kMargin + 2 * (btnW + 6);
    String chip = s_shelfFilter.length() == 0 ? "Shelf: All"
                                              : "Shelf: " + s_shelfFilter;
    Ui::button(cx, y, Ui::W - kMargin - cx, 40, truncStr(chip, 22),
               s_shelfFilter.length() > 0);
    addHit(cx, y, Ui::W - kMargin - cx, 40, HIT_SHELF_CHIP);
  }
  y += 50;

  std::vector<int> idx = displayBookIndices();
  int16_t listBottom = Ui::H - Ui::NAV_BAR_H - 52;
  if (idx.empty()) {
    Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin,
                    s_cachedList.empty()
                        ? "No books yet. Tap Upload above, or copy "
                          ".txt/.epub/.pdf files into /books on the TF card."
                        : "No books match this filter/shelf.", 1);
    return;
  }

  if (!s_settings.libraryCoverView) {
    const int16_t rowH = 76;
    int perPage = (listBottom - y) / rowH;
    if (perPage < 1) perPage = 1;
    int pages = ((int)idx.size() + perPage - 1) / perPage;
    if (s_listPage >= pages) s_listPage = pages - 1;
    if (s_listPage < 0) s_listPage = 0;
    for (int r = 0; r < perPage; r++) {
      int pos = s_listPage * perPage + r;
      if (pos >= (int)idx.size()) break;
      const ReaderBook &b = s_cachedList[idx[pos]];
      int16_t rowY = y + r * rowH;
      Ui::rect(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8, false);
      drawCover(kMargin + 6, rowY + 6, 42, 56, b, false);
      Ui::text(kMargin + 58, rowY + 6, truncStr(b.title, 30), 2, true);
      String sub = b.author.length() > 0 ? truncStr(b.author, 24) + "  •  " : "";
      sub += bookSubLine(b);
      Ui::text(kMargin + 58, rowY + 30, truncStr(sub, 52), 1);
      Ui::progressBar(kMargin + 58, rowY + 48, 220, 7,
                      b.progressPct / 100.0f);
      Ui::text(kMargin + 286, rowY + 44, progressLine(b), 1);
      Ui::text(Ui::W - kMargin - 32, rowY + 20, ">", 2, true);
      addHit(kMargin, rowY, Ui::W - 2 * kMargin - 48, rowH - 8,
             HIT_BOOK, idx[pos]);
      addHit(Ui::W - kMargin - 48, rowY, 48, rowH - 8,
             HIT_BOOK_INFO, idx[pos]);
    }
    drawPageNav(Ui::H - Ui::NAV_BAR_H - 46, s_listPage, pages);
  } else {
    const int16_t cardW = (Ui::W - 2 * kMargin - 16) / 3;
    const int16_t cardH = 224;
    int rows = (listBottom - y) / cardH;
    if (rows < 1) rows = 1;
    int perPage = rows * 3;
    int pages = ((int)idx.size() + perPage - 1) / perPage;
    if (s_listPage >= pages) s_listPage = pages - 1;
    if (s_listPage < 0) s_listPage = 0;
    for (int r = 0; r < perPage; r++) {
      int pos = s_listPage * perPage + r;
      if (pos >= (int)idx.size()) break;
      const ReaderBook &b = s_cachedList[idx[pos]];
      int16_t cx = kMargin + (r % 3) * (cardW + 8);
      int16_t cy = y + (r / 3) * cardH;
      drawCover(cx, cy, cardW, 150, b, true);
      Ui::textWrapped(cx, cy + 156, cardW, truncStr(b.title, 36), 1);
      Ui::progressBar(cx, cy + 196, cardW - 28, 7, b.progressPct / 100.0f);
      Ui::text(cx + cardW - 22, cy + 190, "i", 2, true);
      addHit(cx, cy, cardW, cardH - 8, HIT_BOOK, idx[pos]);
      addHit(cx + cardW - 36, cy + cardH - 44, 36, 36,
             HIT_BOOK_INFO, idx[pos]);
    }
    drawPageNav(Ui::H - Ui::NAV_BAR_H - 46, s_listPage, pages);
  }
}

void drawReadingPage(bool highlightPick) {
  // Theme background.
  if (s_settings.readerTheme == 2) {
    Ui::filledRect(0, Ui::CONTENT_Y, Ui::W, Ui::CONTENT_H, true);
    Ui::setInverted(true);
  } else if (s_settings.readerTheme == 1) {
    Ui::greyRect(0, Ui::CONTENT_Y, Ui::W, Ui::CONTENT_H, 13);
  }
  int16_t margin = marginPx();
  String topTitle = (!s_chapters.empty())
                        ? s_chapters[currentChapterIndex()].title
                        : s_current.title;
  Ui::text(margin, Ui::CONTENT_Y + 8, truncStr(topTitle, 34), 2, true);
  Ui::text(Ui::W - margin - 52, Ui::CONTENT_Y + 8, "Menu", 1, true);
  // Bookmark ribbon if a bookmark is on/near this page.
  int curOff = currentCharOffset();
  for (const auto &b : s_bookmarks) {
    if ((int)b.charOffset >= curOff &&
        (int)b.charOffset < curOff + 3000) {
      Ui::filledRect(Ui::W - margin - 18, Ui::CONTENT_Y, 12, 34, true);
      break;
    }
  }
  Ui::hline(margin, Ui::CONTENT_Y + 44, Ui::W - 2 * margin);

  int16_t lineH = lineHeightPx();
  s_readingLineH = lineH;
  int16_t y = Ui::CONTENT_Y + 52;
  s_readingTextY = y;
  if (highlightPick) {
    Ui::text(margin, y, "Tap a line to highlight its paragraph", 1, true);
    Ui::button(Ui::W - margin - 110, y - 6, 110, 36, "Cancel");
    addHit(Ui::W - margin - 110, y - 6, 110, 36, HIT_BACK_ROW);
    y += 36;
    s_readingTextY = y;
  }
  for (int i = 0; i < s_linesPerPage; i++) {
    int idx = s_lineOffset + i;
    if (idx >= (int)s_lines.size()) break;
    int16_t ly = y + i * lineH;
    // Highlight shading behind highlighted lines (grayscale).
    int lineOff = idx < (int)s_lineCharOffsets.size()
                      ? s_lineCharOffsets[idx] : 0;
    for (const auto &h : s_highlights) {
      int hs = (int)h.charOffset;
      int he = hs + (int)h.text.length();
      if (lineOff >= hs - 40 && lineOff < he) {
        Ui::greyRect(margin - 4, ly - 2, Ui::W - 2 * margin + 8,
                     lineH, s_settings.readerTheme == 2 ? 4 : 11);
        break;
      }
    }
    // Reading ruler: grey band + underline on the current line.
    if (s_settings.readerRuler && !highlightPick && i == s_rulerLine) {
      Ui::greyRect(margin - 6, ly - 3, Ui::W - 2 * margin + 12,
                   lineH, s_settings.readerTheme == 2 ? 5 : 12);
      Ui::hline(margin - 6, ly + lineH - 4, Ui::W - 2 * margin + 12);
    }
    String line = s_lines[idx];
    if (s_settings.readerJustify && !s_settings.readerDyslexiaPreset &&
        line.length() > 0) {
      bool paraEnd = idx + 1 >= (int)s_lines.size() ||
                     s_lines[idx + 1].length() == 0;
      if (!paraEnd) {
        // Pad with extra spaces until the line fills the column
        // in the current font (proportional fonts included).
        int16_t spaceW = readerWidth(" ");
        int pad = spaceW > 0 ? (s_availW - readerWidth(line)) / spaceW : 0;
        if (pad > 0)
          line = String(readerfeat::justifyLine(
                            std::string(line.c_str()),
                            (size_t)(line.length() + pad))
                            .c_str());
      }
    }
    Ui::textReader(margin, ly, line, s_fontSize,
                   s_settings.readerFontFamily, letterExtraPx(),
                   wordExtraPx(), s_settings.readerDyslexiaPreset);
  }

  int pct = readerPagePct();
  int mins = readerMinutesLeft();
  int totalPages = s_linesPerPage > 0
                       ? (((int)s_lines.size() + s_linesPerPage - 1) /
                          s_linesPerPage)
                       : 1;
  if (totalPages < 1) totalPages = 1;
  int pageNo = s_linesPerPage > 0 ? (s_lineOffset / s_linesPerPage) + 1 : 1;
  if (s_lineOffset >= maxLineOffset() && totalPages > 1) pageNo = totalPages;
  if (pageNo > totalPages) pageNo = totalPages;
  int16_t barY = Ui::H - Ui::NAV_BAR_H - 38;
  Ui::progressBar(margin, barY, Ui::W - 2 * margin, 10, pct / 100.0f);
  String footer = String(pct) + "%  •  " + String(mins) + " min left";
  if (!s_scrollMode)
    footer += "  •  Page " + String(pageNo) + "/" + String(totalPages);
  footer += "  •  tap middle for menu";
  Ui::text(margin, Ui::H - Ui::NAV_BAR_H - 22, truncStr(footer, 64), 1);
  Ui::setInverted(false);
}

// Generic sub-list: header + rows + paging. Caller draws row text
// via the row lambda index; hits recorded with itemId (+deleteId).
template <typename RowFn>
void drawSubList(const String &title, int count, int16_t rowH,
                 int itemId, int deleteId, RowFn rowFn,
                 int16_t bottomReserve = 0) {
  Ui::header(title);
  int16_t y = Ui::CONTENT_Y + 56;
  if (s_notice.length() > 0) {
    int n = Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin, s_notice, 1);
    y += n * 12 + 6;
    s_notice = "";
  }
  int16_t bottom = Ui::H - Ui::NAV_BAR_H - 52 - bottomReserve;
  int perPage = (bottom - y) / rowH;
  if (perPage < 1) perPage = 1;
  int pages = count > 0 ? (count + perPage - 1) / perPage : 1;
  if (s_listPage >= pages) s_listPage = pages - 1;
  if (s_listPage < 0) s_listPage = 0;
  if (count == 0) {
    Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin, "Nothing here yet.", 1);
  }
  for (int r = 0; r < perPage; r++) {
    int pos = s_listPage * perPage + r;
    if (pos >= count) break;
    int16_t rowY = y + r * rowH;
    Ui::rect(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8, false);
    rowFn(pos, rowY);
    int16_t mainW = Ui::W - 2 * kMargin - (deleteId ? 52 : 0);
    addHit(kMargin, rowY, mainW, rowH - 8, itemId, pos);
    if (deleteId) {
      Ui::text(Ui::W - kMargin - 34, rowY + 14, "X", 2, true);
      addHit(Ui::W - kMargin - 52, rowY, 52, rowH - 8, deleteId, pos);
    }
  }
  drawPageNav(Ui::H - Ui::NAV_BAR_H - 46, s_listPage, pages);
}

void drawMenu() {
  Ui::header(truncStr(s_current.title, 26));
  int16_t y = Ui::CONTENT_Y + 56;
  if (s_notice.length() > 0) {
    int n = Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin, s_notice, 1);
    y += n * 12 + 6;
    s_notice = "";
  }
  String items[] = {
      "Contents",
      "Add bookmark",
      "Bookmarks (" + String((int)s_bookmarks.size()) + ")",
      "Highlight paragraph",
      "Highlights & Notes (" + String((int)s_highlights.size()) + ")",
      "Search in book",
      "Look up word",
      "Appearance (Aa)",
      "Book details",
      "Library",
      "Back to page",
  };
  const int16_t rowH = 58;
  for (int i = 0; i < 11; i++) {
    int16_t rowY = y + i * rowH;
    if (rowY + rowH > Ui::H - Ui::NAV_BAR_H) break;
    Ui::button(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 10, items[i]);
    addHit(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 10, HIT_MENU_ITEM, i);
  }
}

void drawKeyboard() {
  Ui::header(s_kbTitle);
  int16_t y = Ui::CONTENT_Y + 56;
  Ui::rect(kMargin, y, Ui::W - 2 * kMargin, 64, false);
  Ui::textWrapped(kMargin + 10, y + 10, Ui::W - 2 * kMargin - 20,
                  s_kbText.length() > 0 ? s_kbText : "Type...", 2);
  static const char *rows[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
  const int16_t gap = 6, keyH = 56;
  int16_t rowY[3] = {196, 260, 324};
  int keyIndex = 0;
  for (int r = 0; r < 3; r++) {
    String row = rows[r];
    int n = row.length();
    int16_t keyW = (Ui::W - 2 * kMargin - (n - 1) * gap) / n;
    for (int i = 0; i < n; i++) {
      int16_t kx = kMargin + i * (keyW + gap);
      String label;
      label += (char)(row[i] - 'a' + 'A');
      Ui::button(kx, rowY[r], keyW, keyH, label);
      addHit(kx, rowY[r], keyW, keyH, HIT_KEY, keyIndex++);
    }
  }
  int16_t by = 388;
  Ui::button(kMargin, by, 240, keyH, "Space");
  addHit(kMargin, by, 240, keyH, HIT_KEY, 100);
  Ui::button(kMargin + 248, by, 118, keyH, "Bksp");
  addHit(kMargin + 248, by, 118, keyH, HIT_KB_BACK);
  Ui::button(kMargin + 374, by, 142, keyH, "Done");
  addHit(kMargin + 374, by, 142, keyH, HIT_KB_DONE);
  if (s_kbPurpose == 1) {
    Ui::button(kMargin, by + 72, Ui::W - 2 * kMargin, 52,
               "Skip note — save highlight");
    addHit(kMargin, by + 72, Ui::W - 2 * kMargin, 52, HIT_KB_SKIP);
  }
  Ui::footerHint("Tap keys to type, Done to finish.");
}

char keyboardCharForIndex(int idx) {
  static const char *rows[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
  if (idx == 100) return ' ';
  for (int r = 0; r < 3; r++) {
    int n = (int)strlen(rows[r]);
    if (idx < n) return rows[r][idx];
    idx -= n;
  }
  return '\0';
}

void drawAppearance() {
  Ui::header("Appearance");
  struct Row { String label, value; };
  String spacing = s_settings.readerLineSpacing == 0 ? "Tight"
                   : s_settings.readerLineSpacing >= 2 ? "Wide" : "Normal";
  String margins = s_settings.readerMargin == 0 ? "Narrow"
                   : s_settings.readerMargin >= 2 ? "Wide" : "Normal";
  String theme = s_settings.readerTheme == 2 ? "Dark"
                 : s_settings.readerTheme == 1 ? "Grey" : "White";
  String family = s_settings.readerFontFamily == 1 ? "Serif"
                  : s_settings.readerFontFamily == 2 ? "Mono" : "Sans";
  Row rows[] = {
      {"Font size", s_fontSize <= 1 ? "Small" : s_fontSize >= 3 ? "Large" : "Medium"},
      {"Font", family},
      {"Line spacing", spacing},
      {"Margins", margins},
      {"Justify text", s_settings.readerJustify ? "On" : "Off"},
      {"Theme", theme},
      {"Page turn", s_settings.readerPageAnim == 1 ? "Flash" : "None"},
      {"Reader mode", s_scrollMode ? "Scroll" : "Page"},
      {"Reading goal", String(s_settings.readingGoalMin) + " min/day"},
      {"Dyslexia-friendly", s_settings.readerDyslexiaPreset ? "On" : "Off"},
      {"Reading ruler", s_settings.readerRuler ? "On" : "Off"},
      {"Back to page", ">"},
  };
  int16_t y = Ui::CONTENT_Y + 52;
  const int16_t rowH = 52;
  for (int i = 0; i < 12; i++) {
    int16_t rowY = y + i * rowH;
    Ui::text(kMargin, rowY + 10, rows[i].label, 2);
    int16_t vw = rows[i].value.length() * Ui::charWidth(2);
    Ui::text(Ui::W - kMargin - vw, rowY + 10, rows[i].value, 2, true);
    Ui::hline(kMargin, rowY + rowH - 12, Ui::W - 2 * kMargin);
    addHit(kMargin, rowY, Ui::W - 2 * kMargin, rowH, HIT_APPEAR_ROW, i);
  }
  Ui::footerHint("Dyslexia-friendly: wider spacing, left-aligned, ruler.");
}

void drawDetail() {
  const ReaderBook *b = findBook(s_detailFilename);
  Ui::header("Book details");
  if (!b) {
    Ui::text(kMargin, Ui::CONTENT_Y + 64, "Book not found.", 2);
    return;
  }
  int16_t y = Ui::CONTENT_Y + 56;
  drawCover(kMargin, y, 150, 210, *b, true);
  int16_t tx = kMargin + 166;
  Ui::textWrapped(tx, y, Ui::W - tx - kMargin, b->title, 2);
  y += 76;
  if (b->author.length() > 0) {
    Ui::text(tx, y, truncStr(b->author, 30), 1);
    y += 22;
  }
  Ui::text(tx, y, bookSubLine(*b), 1);
  y += 22;
  Ui::text(tx, y, progressLine(*b), 1);
  y += 22;
  Ui::progressBar(tx, y, Ui::W - tx - kMargin, 8, b->progressPct / 100.0f);
  y = Ui::CONTENT_Y + 56 + 226;
  struct Btn { String label; int id; };
  Btn btns[] = {
      {b->onCard ? "Open book" : "Download book", HIT_DETAIL_OPEN},
      {"Status: " + statusLabel(b->status), HIT_DETAIL_STATUS},
      {"Shelf: " + (b->shelf.length() > 0 ? b->shelf : String("None")),
       HIT_DETAIL_SHELF},
      {"Export highlights & bookmarks", HIT_DETAIL_EXPORT},
      {"Back", HIT_BACK_ROW},
  };
  for (int i = 0; i < 5; i++) {
    int16_t rowY = y + i * 64;
    Ui::button(kMargin, rowY, Ui::W - 2 * kMargin, 52,
               truncStr(btns[i].label, 40));
    addHit(kMargin, rowY, Ui::W - 2 * kMargin, 52, btns[i].id);
  }
  if (s_notice.length() > 0) {
    Ui::textWrapped(kMargin, y + 5 * 64 + 4, Ui::W - 2 * kMargin,
                    s_notice, 1);
    s_notice = "";
  }
}

bool s_wordsPageMode = false;
std::vector<String> s_shownWords;
void drawWords() {
  // Two modes: saved words, or words on the current page.
  std::vector<String> words;
  if (s_wordsPageMode && s_open) {
    String pageText;
    for (int i = 0; i < s_linesPerPage; i++) {
      int idx = s_lineOffset + i;
      if (idx >= (int)s_lines.size()) break;
      pageText += s_lines[idx] + " ";
    }
    auto ws = readerfeat::wordsOnPage(std::string(pageText.c_str()), 80);
    for (const auto &w : ws) words.push_back(String(w.c_str()));
  } else {
    words = s_savedWords;
  }
  Ui::header(s_wordsPageMode ? "Words on this page" : "Saved words");
  int16_t y = Ui::CONTENT_Y + 52;
  Ui::button(kMargin, y, 240, 44,
             s_wordsPageMode ? "Saved words" : "Words on page");
  addHit(kMargin, y, 240, 44, HIT_WORD_ITEM, -2);
  Ui::button(kMargin + 252, y, 240, 44, "Type a word");
  addHit(kMargin + 252, y, 240, 44, HIT_WORD_TYPE);
  y += 54;
  int16_t bottom = Ui::H - Ui::NAV_BAR_H - 52;
  const int16_t rowH = 58;
  int perPage = (bottom - y) / rowH;
  if (perPage < 1) perPage = 1;
  int pages = words.empty() ? 1 : ((int)words.size() + perPage - 1) / perPage;
  if (s_listPage >= pages) s_listPage = pages - 1;
  if (s_listPage < 0) s_listPage = 0;
  if (words.empty())
    Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin,
                    s_wordsPageMode
                        ? "Open a book first, then tap a word here."
                        : "No saved words yet. Look up a word while "
                          "reading and save it for later.", 1);
  for (int r = 0; r < perPage; r++) {
    int pos = s_listPage * perPage + r;
    if (pos >= (int)words.size()) break;
    int16_t rowY = y + r * rowH;
    Ui::rect(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8, false);
    Ui::text(kMargin + 10, rowY + 8, words[pos], 2, true);
    const char *def = readerfeat::lookupWord(
        std::string(words[pos].c_str()));
    Ui::text(kMargin + 10, rowY + 32,
             truncStr(def ? String(def) : String("Not in offline dictionary"),
                      58), 1);
    addHit(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8,
           HIT_WORD_ITEM, pos);
  }
  s_shownWords = words;  // for tap handling
  drawPageNav(Ui::H - Ui::NAV_BAR_H - 46, s_listPage, pages);
}

void drawWordDetail() {
  Ui::header(truncStr(s_wordDetail, 26));
  int16_t y = Ui::CONTENT_Y + 64;
  const char *def = readerfeat::lookupWord(
      std::string(s_wordDetail.c_str()));
  if (def) {
    int n = Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin,
                            String(def), 2);
    y += n * 24 + 24;
  } else {
    int n = Ui::textWrapped(
        kMargin, y, Ui::W - 2 * kMargin,
        "Not in the small offline dictionary. Save it and look it "
        "up later on your phone.", 2);
    y += n * 24 + 24;
  }
  bool saved = false;
  for (const auto &w : s_savedWords)
    if (w == s_wordDetail) saved = true;
  Ui::button(kMargin, y, Ui::W - 2 * kMargin, 52,
             saved ? "Remove from saved words" : "Save word for later");
  addHit(kMargin, y, Ui::W - 2 * kMargin, 52, HIT_WORD_SAVE);
  y += 64;
  Ui::button(kMargin, y, Ui::W - 2 * kMargin, 52, "Back");
  addHit(kMargin, y, Ui::W - 2 * kMargin, 52, HIT_BACK_ROW);
}


// ------------------------------------------------ sub-screen taps
bool s_shelfAssignPending = false;

void syncSettingsOut(Settings &settings) {
  settings = s_settings;
  Store::saveSettings(settings);
}
void repaginateKeepingPlace() {
  int off = currentCharOffset();
  repaginate();
  jumpToCharOffset(off);
}
void goView(RView v) {
  s_view = v;
  s_listPage = 0;
}

int openBookAtIndex(int index, Settings &settings) {
  if (index < 0 || index >= (int)s_cachedList.size()) return 1;
  ReaderBook b = s_cachedList[index];
  if (!b.onCard) {
    BookInfo info;
    info.title = b.title;
    info.file = b.filename;
    for (const auto &h : s_cachedHosted)
      if (baseName(h.file) == b.filename) info = h;
    if (info.url.length() == 0) {
      s_notice = "No download URL for this book.";
      return 1;
    }
    if (downloadBook(info)) {
      s_notice = "Downloaded " + b.title + ".";
      readerListBooks(s_cachedHosted);
    } else {
      s_notice = "Download failed.";
    }
    return 1;
  }
  readerOpenBook(b, settings);
  return 1;
}

void saveHighlightWithNote(const String &note) {
  readerfeat::Highlight h;
  h.charOffset = (size_t)(s_pendingHighlightOffset < 0
                              ? 0 : s_pendingHighlightOffset);
  h.text = s_pendingHighlight.c_str();
  h.note = note.c_str();
  s_highlights.push_back(h);
  std::sort(s_highlights.begin(), s_highlights.end(),
            [](const readerfeat::Highlight &a,
               const readerfeat::Highlight &b) {
              return a.charOffset < b.charOffset;
            });
  saveAnnotations();
  s_notice = "Highlight saved.";
  goView(RView::Highlights);
}

void runSearch() {
  s_searchHits = readerfeat::searchText(std::string(s_text.c_str()),
                                        std::string(s_searchQuery.c_str()));
  s_searchIdx = -1;
}
void jumpToSearchHit(int idx) {
  if (s_searchHits.empty()) return;
  if (idx < 0) idx = (int)s_searchHits.size() - 1;
  if (idx >= (int)s_searchHits.size()) idx = 0;
  s_searchIdx = idx;
  jumpToCharOffset((int)s_searchHits[idx].charOffset);
  s_view = RView::Reading;
}

void cycleShelfForDetail(Settings &settings) {
  (void)settings;
  const ReaderBook *b = findBook(s_detailFilename);
  if (!b) return;
  String cur = b->shelf;
  // None -> shelf[0] -> ... -> shelf[n-1] -> New shelf... -> None
  int pos = -1;
  for (int i = 0; i < (int)s_shelves.size(); i++)
    if (s_shelves[i] == cur) pos = i;
  loadLibrary();
  LibMeta &m = metaFor(s_detailFilename);
  if (cur.length() == 0 && !s_shelves.empty()) {
    m.shelf = s_shelves[0];
  } else if (pos >= 0 && pos + 1 < (int)s_shelves.size()) {
    m.shelf = s_shelves[pos + 1];
  } else if (pos >= 0 || s_shelves.empty()) {
    // Last shelf (or none exist): offer creating a new one.
    s_shelfAssignPending = true;
    s_kbPurpose = 2;
    s_kbTitle = "New shelf";
    s_kbText = "";
    goView(RView::Keyboard);
    return;
  }
  saveLibrary();
  readerListBooks(s_cachedHosted);
}

int handleMenuItem(int item, Settings &settings) {
  (void)settings;
  switch (item) {
    case 0: buildToc(); goView(RView::Toc); break;
    case 1: {  // Add bookmark
      readerfeat::Bookmark bm;
      bm.charOffset = (size_t)currentCharOffset();
      bm.pct = readerPagePct();
      bm.snippet = readerfeat::snippetAround(
          std::string(s_text.c_str()), bm.charOffset, 50);
      if (readerfeat::addBookmark(s_bookmarks, bm)) {
        saveAnnotations();
        s_notice = "Bookmark added at " + String(bm.pct) + "%.";
      } else {
        s_notice = "Already bookmarked near here.";
      }
      break;  // stay in menu, notice shows
    }
    case 2: goView(RView::Bookmarks); break;
    case 3: s_view = RView::HighlightPick; break;
    case 4: goView(RView::Highlights); break;
    case 5:
      if (s_searchQuery.length() > 0 && !s_searchHits.empty()) {
        goView(RView::Search);
      } else {
        s_kbPurpose = 0;
        s_kbTitle = "Search in book";
        s_kbText = s_searchQuery;
        goView(RView::Keyboard);
      }
      break;
    case 6:
      s_wordsPageMode = true;
      s_wordFromReading = true;
      goView(RView::Words);
      break;
    case 7: s_view = RView::Appearance; break;
    case 8:
      s_detailFilename = s_current.filename;
      s_detailFromReading = true;
      s_view = RView::Detail;
      break;
    case 9: readerCloseBook(); break;  // to library
    case 10: s_view = RView::Reading; break;
    default: break;
  }
  return 1;
}

int handleAppearanceRow(int row, Settings &settings) {
  bool repaginateNeeded = false;
  switch (row) {
    case 0:
      s_fontSize = s_fontSize >= 3 ? 1 : (uint8_t)(s_fontSize + 1);
      s_settings.fontSize = s_fontSize;
      repaginateNeeded = true;
      break;
    case 1:  // Font family: Sans -> Serif -> Mono
      s_settings.readerFontFamily =
          (uint8_t)((s_settings.readerFontFamily + 1) % 3);
      repaginateNeeded = true;
      break;
    case 2:
      s_settings.readerLineSpacing =
          (uint8_t)((s_settings.readerLineSpacing + 1) % 3);
      repaginateNeeded = true;
      break;
    case 3:
      s_settings.readerMargin = (uint8_t)((s_settings.readerMargin + 1) % 3);
      repaginateNeeded = true;
      break;
    case 4: s_settings.readerJustify = !s_settings.readerJustify; break;
    case 5:
      s_settings.readerTheme = (uint8_t)((s_settings.readerTheme + 1) % 3);
      break;
    case 6:
      s_settings.readerPageAnim =
          (uint8_t)((s_settings.readerPageAnim + 1) % 2);
      break;
    case 7:
      s_scrollMode = !s_scrollMode;
      s_settings.readerScrollMode = s_scrollMode;
      repaginateNeeded = true;
      break;
    case 8: {
      static const uint8_t goals[] = {5, 10, 20, 30, 45, 60};
      int gi = 2;
      for (int i = 0; i < 6; i++)
        if (goals[i] == s_settings.readingGoalMin) gi = i;
      s_settings.readingGoalMin = goals[(gi + 1) % 6];
      break;
    }
    case 9:
      applyReaderDyslexiaPreset(s_settings,
                                !s_settings.readerDyslexiaPreset);
      s_rulerLine = 0;
      repaginateNeeded = true;
      break;
    case 10:
      s_settings.readerRuler = !s_settings.readerRuler;
      s_rulerLine = 0;
      break;
    case 11: s_view = RView::Reading; break;
    default: break;
  }
  syncSettingsOut(settings);
  if (repaginateNeeded && s_open) repaginateKeepingPlace();
  return 1;
}

int handleKeyboardDone(Settings &settings) {
  String text = s_kbText;
  text.trim();
  switch (s_kbPurpose) {
    case 0:  // search
      s_searchQuery = text;
      runSearch();
      goView(RView::Search);
      break;
    case 1:  // highlight note
      saveHighlightWithNote(text);
      break;
    case 2: {  // new shelf
      if (text.length() > 0) {
        loadLibrary();
        bool exists = false;
        for (const auto &sh : s_shelves)
          if (sh == text) exists = true;
        if (!exists && s_shelves.size() < 20) s_shelves.push_back(text);
        if (s_shelfAssignPending && s_detailFilename.length() > 0)
          metaFor(s_detailFilename).shelf = text;
        saveLibrary();
        readerListBooks(s_cachedHosted);
        s_notice = "Shelf \"" + text + "\" ready.";
      }
      s_shelfAssignPending = false;
      s_view = s_detailFilename.length() > 0 && s_detailFromReading == false
                   ? RView::Detail
                   : (s_open ? RView::Menu : RView::Shelves);
      if (!s_open && s_detailFilename.length() == 0) s_view = RView::Shelves;
      break;
    }
    case 3: {  // type a word
      std::string w = readerfeat::cleanWord(std::string(text.c_str()));
      s_wordDetail = String(w.c_str());
      s_view = RView::WordDetail;
      break;
    }
    default: s_view = RView::Library; break;
  }
  (void)settings;
  return 1;
}

int handleHit(const Hit &hit, Settings &settings) {
  switch (hit.id) {
    case HIT_UPLOAD: return 2;
    case HIT_CONTINUE: {
      const ReaderBook *b = findBook(s_continueFilename);
      if (b) return openBookAtIndex((int)(b - &s_cachedList[0]), settings);
      return 1;
    }
    case HIT_BOOK: return openBookAtIndex(hit.index, settings);
    case HIT_BOOK_INFO:
      if (hit.index >= 0 && hit.index < (int)s_cachedList.size()) {
        s_detailFilename = s_cachedList[hit.index].filename;
        s_detailFromReading = false;
        s_view = RView::Detail;
      }
      return 1;
    case HIT_VIEW_TOGGLE:
      s_settings.libraryCoverView = !s_settings.libraryCoverView;
      s_listPage = 0;
      syncSettingsOut(settings);
      return 1;
    case HIT_SORT:
      s_settings.librarySort = (uint8_t)((s_settings.librarySort + 1) % 3);
      s_listPage = 0;
      syncSettingsOut(settings);
      readerListBooks(s_cachedHosted);
      return 1;
    case HIT_FILTER:
      s_settings.libraryFilter =
          (uint8_t)((s_settings.libraryFilter + 1) % 4);
      s_listPage = 0;
      syncSettingsOut(settings);
      return 1;
    case HIT_SHELVES: goView(RView::Shelves); return 1;
    case HIT_WORDS:
      s_wordsPageMode = false;
      s_wordFromReading = false;
      goView(RView::Words);
      return 1;
    case HIT_SHELF_CHIP: {
      // Cycle All -> each shelf -> All.
      if (s_shelfFilter.length() == 0 && !s_shelves.empty()) {
        s_shelfFilter = s_shelves[0];
      } else {
        int pos = -1;
        for (int i = 0; i < (int)s_shelves.size(); i++)
          if (s_shelves[i] == s_shelfFilter) pos = i;
        s_shelfFilter = (pos >= 0 && pos + 1 < (int)s_shelves.size())
                            ? s_shelves[pos + 1] : String("");
      }
      s_listPage = 0;
      return 1;
    }
    case HIT_PAGE_PREV: if (s_listPage > 0) s_listPage--; return 1;
    case HIT_PAGE_NEXT: s_listPage++; return 1;
    case HIT_MENU_ITEM: return handleMenuItem(hit.index, settings);
    case HIT_TOC_ITEM:
      if (hit.index >= 0 && hit.index < (int)s_toc.size()) {
        jumpToCharOffset((int)s_toc[hit.index].charOffset);
        s_view = RView::Reading;
      }
      return 1;
    case HIT_BOOKMARK_ITEM:
      if (hit.index >= 0 && hit.index < (int)s_bookmarks.size()) {
        jumpToCharOffset((int)s_bookmarks[hit.index].charOffset);
        s_view = RView::Reading;
      }
      return 1;
    case HIT_BOOKMARK_DEL:
      if (hit.index >= 0 && hit.index < (int)s_bookmarks.size()) {
        s_bookmarks.erase(s_bookmarks.begin() + hit.index);
        saveAnnotations();
        s_notice = "Bookmark removed.";
      }
      return 1;
    case HIT_ADD_BOOKMARK: return handleMenuItem(1, settings);
    case HIT_HIGHLIGHT_ITEM:
      if (hit.index >= 0 && hit.index < (int)s_highlights.size()) {
        jumpToCharOffset((int)s_highlights[hit.index].charOffset);
        s_view = RView::Reading;
      }
      return 1;
    case HIT_HIGHLIGHT_DEL:
      if (hit.index >= 0 && hit.index < (int)s_highlights.size()) {
        s_highlights.erase(s_highlights.begin() + hit.index);
        saveAnnotations();
        s_notice = "Highlight removed.";
      }
      return 1;
    case HIT_EXPORT:
    case HIT_DETAIL_EXPORT: {
      const ReaderBook *b = hit.id == HIT_EXPORT
                                ? &s_current
                                : findBook(s_detailFilename);
      if (!b) return 1;
      String path;
      if (s_open && b->filename == s_current.filename) {
        path = exportAnnotations(*b, s_highlights, s_bookmarks);
      } else {
        auto keepMarks = s_bookmarks;
        auto keepHls = s_highlights;
        loadAnnotations(b->filename);
        path = exportAnnotations(*b, s_highlights, s_bookmarks);
        s_bookmarks = keepMarks;
        s_highlights = keepHls;
      }
      s_notice = path.length() > 0
                     ? "Exported to " + path
                     : "Export needs an SD card.";
      return 1;
    }
    case HIT_SEARCH_ITEM:
      jumpToSearchHit(hit.index);
      return 1;
    case HIT_SEARCH_NEW:
      s_kbPurpose = 0;
      s_kbTitle = "Search in book";
      s_kbText = s_searchQuery;
      goView(RView::Keyboard);
      return 1;
    case HIT_SEARCH_PREV: jumpToSearchHit(s_searchIdx - 1); return 1;
    case HIT_SEARCH_NEXT: jumpToSearchHit(s_searchIdx + 1); return 1;
    case HIT_KEY: {
      char c = keyboardCharForIndex(hit.index);
      int cap = s_kbPurpose == 0 ? 40 : s_kbPurpose == 2 ? 24
                : s_kbPurpose == 3 ? 32 : 140;
      if (c && (int)s_kbText.length() < cap) s_kbText += c;
      return 1;
    }
    case HIT_KB_BACK:
      if (s_kbText.length() > 0)
        s_kbText.remove(s_kbText.length() - 1);
      return 1;
    case HIT_KB_DONE: return handleKeyboardDone(settings);
    case HIT_KB_SKIP: saveHighlightWithNote(""); return 1;
    case HIT_APPEAR_ROW: return handleAppearanceRow(hit.index, settings);
    case HIT_DETAIL_OPEN: {
      const ReaderBook *b = findBook(s_detailFilename);
      if (b) return openBookAtIndex((int)(b - &s_cachedList[0]), settings);
      return 1;
    }
    case HIT_DETAIL_STATUS: {
      loadLibrary();
      LibMeta &m = metaFor(s_detailFilename);
      m.status = (uint8_t)((m.status + 1) % 3);
      if (m.status == 2) m.progressPct = 100;
      saveLibrary();
      readerListBooks(s_cachedHosted);
      return 1;
    }
    case HIT_DETAIL_SHELF: cycleShelfForDetail(settings); return 1;
    case HIT_SHELF_ITEM:
      if (hit.index >= 0 && hit.index < (int)s_shelves.size()) {
        s_shelfFilter = s_shelves[hit.index];
        s_listPage = 0;
        s_view = RView::Library;
      }
      return 1;
    case HIT_SHELF_NEW:
      s_shelfAssignPending = false;
      s_detailFilename = "";
      s_kbPurpose = 2;
      s_kbTitle = "New shelf";
      s_kbText = "";
      goView(RView::Keyboard);
      return 1;
    case HIT_SHELF_DEL:
      if (hit.index >= 0 && hit.index < (int)s_shelves.size()) {
        String gone = s_shelves[hit.index];
        s_shelves.erase(s_shelves.begin() + hit.index);
        loadLibrary();
        for (auto &m : s_metas)
          if (m.shelf == gone) m.shelf = "";
        if (s_shelfFilter == gone) s_shelfFilter = "";
        saveLibrary();
        readerListBooks(s_cachedHosted);
        s_notice = "Shelf removed; books kept.";
      }
      return 1;
    case HIT_WORD_ITEM:
      if (hit.index == -2) {
        s_wordsPageMode = !s_wordsPageMode;
        s_listPage = 0;
      } else if (hit.index >= 0 && hit.index < (int)s_shownWords.size()) {
        s_wordDetail = s_shownWords[hit.index];
        s_view = RView::WordDetail;
      }
      return 1;
    case HIT_WORD_TYPE:
      s_kbPurpose = 3;
      s_kbTitle = "Look up word";
      s_kbText = "";
      goView(RView::Keyboard);
      return 1;
    case HIT_WORD_SAVE: {
      loadLibrary();
      bool saved = false;
      for (int i = 0; i < (int)s_savedWords.size(); i++) {
        if (s_savedWords[i] == s_wordDetail) {
          s_savedWords.erase(s_savedWords.begin() + i);
          saved = true;
          break;
        }
      }
      if (!saved && s_wordDetail.length() > 0)
        s_savedWords.push_back(s_wordDetail);
      saveLibrary();
      return 1;
    }
    case HIT_BACK_ROW:
      if (s_view == RView::Detail)
        s_view = s_detailFromReading && s_open ? RView::Menu
                                               : RView::Library;
      else if (s_view == RView::WordDetail)
        goView(RView::Words);
      else if (s_view == RView::HighlightPick)
        s_view = RView::Menu;
      else if (s_open)
        s_view = RView::Menu;
      else
        s_view = RView::Library;
      return 1;
    default: return 0;
  }
}


}  // namespace

// ------------------------------------------------------------------ public API
void readerSyncSettings(const Settings &settings) {
  // Keep the open book's font/mode in step with Settings.
  bool fontChanged = settings.fontSize != s_fontSize ||
                     settings.readerFontFamily != s_settings.readerFontFamily;
  s_settings = settings;
  s_scrollMode = settings.readerScrollMode;
  if (s_open && fontChanged) {
    s_fontSize = settings.fontSize;
    int off = currentCharOffset();
    repaginate();
    jumpToCharOffset(off);
  } else {
    s_fontSize = settings.fontSize;
  }
}

void readerSetTodayKey(const String &todayKey) { s_todayKey = todayKey; }

std::vector<ReaderBook> readerListBooks(const std::vector<BookInfo> &hostedBooks) {
  s_cachedHosted = hostedBooks;
  loadLibrary();
  std::vector<ReaderBook> list;
  std::vector<String> onCardNames;
  bool metaDirty = false;

  auto applyMeta = [&](ReaderBook &b, long fileMtime) {
    LibMeta &m = metaFor(b.filename);
    if (m.title.length() == 0) { m.title = b.title; metaDirty = true; }
    if (m.author.length() == 0 && b.author.length() > 0) {
      m.author = b.author;
      metaDirty = true;
    }
    if (b.title.length() == 0) b.title = m.title;
    if (b.author.length() == 0) b.author = m.author;
    if (m.added == 0) {
      m.added = fileMtime > 0 ? fileMtime : ++s_counter;
      metaDirty = true;
    }
    int legacyPct = savedProgressPct(b.filename);
    if (legacyPct > m.progressPct) {
      m.progressPct = legacyPct;
      metaDirty = true;
    }
    if (m.progressPct >= 99 && m.status != 2) {
      m.status = 2;
      metaDirty = true;
    } else if (m.progressPct > 0 && m.status == 0) {
      m.status = 1;
      metaDirty = true;
    }
    b.progressPct = m.progressPct;
    b.estMinutesLeft = m.estMinutesLeft;
    b.status = m.status;
    b.shelf = m.shelf;
    b.lastOpened = m.lastOpened;
    b.added = m.added;
  };

  if (Store::sdAvailable()) {
    File dir = SD.open(BOOKS_DIR);
    if (dir) {
      while (true) {
        File entry = dir.openNextFile();
        if (!entry) break;
        String name = baseName(String(entry.name()));
        bool isDir = entry.isDirectory();
        long mtime = (long)entry.getLastWrite();
        entry.close();
        if (isDir || name.startsWith(".")) continue;
        bool isEpub = endsWithIgnoreCase(name, ".epub");
        bool isTxt = endsWithIgnoreCase(name, ".txt");
        bool isPdf = endsWithIgnoreCase(name, ".pdf");
        if (!isEpub && !isTxt && !isPdf) continue;
        ReaderBook b;
        b.filename = name;
        b.isEpub = isEpub;
        b.isPdf = isPdf;
        b.onCard = true;
        if (isEpub) {
          String author;
          String coverEntry;
          String meta = epubMetaFromFile(bookPath(name), author, coverEntry);
          b.title = meta.length() > 0 ? meta : stripExtension(name);
          b.author = author;
          b.hasCoverMeta = coverEntry.length() > 0;
          // First listing extracts/caches the embedded cover.
          maybeExtractEmbeddedCover(name, bookPath(name), coverEntry);
        } else {
          String stem = stripExtension(name);
          int dash = stem.indexOf(" - ");
          if (dash > 0) {
            b.title = stem.substring(0, dash);
            b.author = stem.substring(dash + 3);
          } else {
            b.title = stem;
          }
        }
        b.hasCoverImage = coverExists(name);
        applyMeta(b, mtime);
        onCardNames.push_back(name);
        list.push_back(b);
      }
      dir.close();
    }
  }

  for (const auto &h : hostedBooks) {
    String fn = baseName(h.file);
    bool already = false;
    for (const auto &n : onCardNames)
      if (n == fn) already = true;
    if (already) continue;
    ReaderBook b;
    b.title = h.title.length() > 0 ? h.title : stripExtension(fn);
    b.filename = fn;
    b.isEpub = endsWithIgnoreCase(fn, ".epub");
    b.isPdf = endsWithIgnoreCase(fn, ".pdf");
    b.onCard = false;
    applyMeta(b, 0);
    list.push_back(b);
  }

  // Sort for display (filter/shelf applied in drawLibrary).
  std::vector<readerfeat::BookMeta> metas;
  for (const auto &b : list) {
    readerfeat::BookMeta m;
    m.filename = b.filename.c_str();
    m.title = b.title.c_str();
    m.author = b.author.c_str();
    m.shelf = b.shelf.c_str();
    m.status = (readerfeat::BookStatus)b.status;
    m.lastOpened = b.lastOpened;
    m.added = b.added;
    m.progressPct = b.progressPct;
    m.onCard = b.onCard;
    metas.push_back(m);
  }
  readerfeat::sortBookMetas(metas, s_settings.librarySort);
  std::vector<ReaderBook> sorted;
  for (const auto &m : metas)
    for (const auto &b : list)
      if (b.filename == String(m.filename.c_str())) sorted.push_back(b);
  if (metaDirty) saveLibrary();
  s_cachedList = sorted;
  return sorted;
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
  s_lineCharOffsets.clear();
  s_chapters.clear();
  s_chapterStartChar.clear();
  g_chapterTitles.clear();
  s_epubNav.clear();
  s_spinePaths.clear();
  s_spineCharOffsets.clear();
  s_toc.clear();
  s_searchHits.clear();
  s_searchIdx = -1;
  s_lineOffset = 0;
  s_rulerLine = 0;
  s_turns = 0;
  s_fullRefreshPending = false;

  bool ok = false;
  if (book.isEpub) {
    EpubResult r = loadEpub(path, s_text);
    if (r == EPUB_UNSUPPORTED) {
      s_notice = kEpubBlockedMsg;
      s_text = "";
      s_view = RView::Library;
      return false;
    }
    if (r != EPUB_OK) {
      s_notice = "This EPUB could not be read.";
      s_view = RView::Library;
      return false;
    }
    if (s_epubAuthor.length() > 0) s_current.author = s_epubAuthor;
    s_current.hasCoverMeta = s_epubHasCover;
    maybeExtractEmbeddedCover(book.filename, path, s_epubCoverPath);
    s_current.hasCoverImage = coverExists(book.filename);
    ok = true;
  } else if (book.isPdf) {
    g_chapterTitles.push_back(book.title);
    s_chapterStartChar.push_back(0);
    PdfResult r = loadPdf(path, book.filename, s_text);
    if (r == PdfResult::ENCRYPTED) {
      s_notice = "This PDF is encrypted / password-protected — this "
                 "reader cannot open it.";
      s_view = RView::Library;
      return false;
    }
    if (r == PdfResult::NO_TEXT) {
      s_notice = "No extractable text in this PDF — it may be scanned "
                 "images. Convert it to TXT or EPUB first.";
      s_view = RView::Library;
      return false;
    }
    if (r != PdfResult::OK) {
      s_notice = "This PDF could not be read.";
      s_view = RView::Library;
      return false;
    }
    ok = true;
  } else {
    g_chapterTitles.push_back(book.title);
    s_chapterStartChar.push_back(0);
    ok = loadTxt(path, s_text);
    if (!ok) {
      s_notice = "This book could not be read.";
      s_view = RView::Library;
      return false;
    }
  }

  s_totalWords = countWords(s_text);
  repaginate();
  restoreProgress();
  s_open = true;
  buildToc();
  loadAnnotations(book.filename);
  s_openMillis = millis();
  s_sessionPages = 0;
  s_view = RView::Reading;

  // Library metadata: last-opened, Continue Reading, status.
  loadLibrary();
  LibMeta &m = metaFor(book.filename);
  m.title = s_current.title;
  if (s_current.author.length() > 0) m.author = s_current.author;
  m.lastOpened = ++s_counter;
  m.progressPct = readerPagePct();
  m.estMinutesLeft = readerMinutesLeft();
  m.status = m.progressPct >= 99 ? 2 : 1;
  s_current.status = m.status;
  s_current.progressPct = m.progressPct;
  s_current.estMinutesLeft = m.estMinutesLeft;
  s_continueFilename = book.filename;
  saveLibrary();
  Serial.print("[reader] opened ");
  Serial.print(book.filename);
  Serial.print(" lines=");
  Serial.println((int)s_lines.size());
  return true;
}

void readerCloseBook() {
  if (!s_open) {
    s_view = RView::Library;
    return;
  }
  flushReadingStats();
  saveProgress();
  loadLibrary();
  LibMeta &m = metaFor(s_current.filename);
  m.progressPct = readerPagePct();
  m.estMinutesLeft = readerMinutesLeft();
  if (m.progressPct >= 99) m.status = 2;
  else if (m.status == 0) m.status = 1;
  saveLibrary();
  s_open = false;
  s_text = "";
  s_lines.clear();
  s_lineCharOffsets.clear();
  s_chapters.clear();
  s_chapterStartChar.clear();
  g_chapterTitles.clear();
  s_toc.clear();
  s_bookmarks.clear();
  s_highlights.clear();
  s_searchHits.clear();
  s_lineOffset = 0;
  s_view = RView::Library;
  s_listPage = 0;
  Serial.println("[reader] closed, progress saved");
}

bool readerBack() {
  switch (s_view) {
    case RView::Library: return false;
    case RView::Reading:
      readerCloseBook();
      return true;
    case RView::Menu:
    case RView::Appearance:
    case RView::HighlightPick:
      s_view = RView::Reading;
      return true;
    case RView::Toc:
    case RView::Bookmarks:
    case RView::Highlights:
    case RView::Search:
      s_view = RView::Menu;
      return true;
    case RView::Keyboard:
      if (s_kbPurpose == 0) s_view = RView::Menu;
      else if (s_kbPurpose == 1) s_view = RView::HighlightPick;
      else if (s_kbPurpose == 3) goView(RView::Words);
      else s_view = s_open ? RView::Menu : RView::Shelves;
      return true;
    case RView::Detail:
      s_view = s_detailFromReading && s_open ? RView::Menu
                                             : RView::Library;
      return true;
    case RView::Shelves:
      s_view = RView::Library;
      return true;
    case RView::Words:
      s_view = s_wordFromReading && s_open ? RView::Menu
                                           : RView::Library;
      return true;
    case RView::WordDetail:
      goView(RView::Words);
      return true;
  }
  return false;
}

void readerDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  Ui::clear();
  Ui::setInverted(false);
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  s_rowHits.clear();
  s_hits.clear();
  s_uploadBtnY = -1;
  loadLibrary();

  switch (s_view) {
    case RView::Library:
      drawLibrary();
      Ui::footerHint("Tap a book to read, > for details/status/shelf");
      break;
    case RView::Reading:
      if (s_open) drawReadingPage(false);
      else drawLibrary();
      break;
    case RView::HighlightPick:
      drawReadingPage(true);
      break;
    case RView::Menu: drawMenu(); break;
    case RView::Appearance: drawAppearance(); break;
    case RView::Detail: drawDetail(); break;
    case RView::Keyboard: drawKeyboard(); break;
    case RView::Toc:
      drawSubList("Contents", (int)s_toc.size(), 58, HIT_TOC_ITEM, 0,
                  [&](int pos, int16_t rowY) {
                    int pct = s_text.length() > 0
                                  ? (int)(s_toc[pos].charOffset * 100 /
                                          (size_t)s_text.length())
                                  : 0;
                    Ui::text(kMargin + 10, rowY + 8,
                             truncStr(String(s_toc[pos].title.c_str()), 38),
                             2, true);
                    Ui::text(kMargin + 10, rowY + 32,
                             String(pct) + "% through the book", 1);
                  });
      Ui::footerHint("Tap a chapter to jump there.");
      break;
    case RView::Bookmarks:
      drawSubList("Bookmarks", (int)s_bookmarks.size(), 72,
                  HIT_BOOKMARK_ITEM, HIT_BOOKMARK_DEL,
                  [&](int pos, int16_t rowY) {
                    Ui::text(kMargin + 10, rowY + 6,
                             String(s_bookmarks[pos].pct) + "%", 2, true);
                    Ui::textWrapped(kMargin + 10, rowY + 32,
                                    Ui::W - 2 * kMargin - 72,
                                    truncStr(String(s_bookmarks[pos]
                                                        .snippet.c_str()),
                                             110),
                                    1);
                  });
      Ui::footerHint("Tap to jump, X to remove. Add from the book menu.");
      break;
    case RView::Highlights: {
      // Export button above the list (drawn after, hit on top).
      drawSubList("Highlights & Notes", (int)s_highlights.size(), 88,
                  HIT_HIGHLIGHT_ITEM, HIT_HIGHLIGHT_DEL,
                  [&](int pos, int16_t rowY) {
                    Ui::textWrapped(kMargin + 10, rowY + 6,
                                    Ui::W - 2 * kMargin - 72,
                                    truncStr(String(s_highlights[pos]
                                                        .text.c_str()),
                                             130),
                                    1);
                    if (s_highlights[pos].note.length() > 0)
                      Ui::text(kMargin + 10, rowY + 56,
                               truncStr("Note: " +
                                            String(s_highlights[pos]
                                                       .note.c_str()),
                                        56),
                               1, true);
                  }, 54);
      int16_t ey = Ui::H - Ui::NAV_BAR_H - 100;
      Ui::button(kMargin, ey, Ui::W - 2 * kMargin, 44,
                 "Export highlights & bookmarks (.txt)");
      addHit(kMargin, ey, Ui::W - 2 * kMargin, 44, HIT_EXPORT);
      break;
    }
    case RView::Search: {
      Ui::header("Search");
      int16_t y = Ui::CONTENT_Y + 52;
      Ui::text(kMargin, y,
               "\"" + truncStr(s_searchQuery, 30) + "\" — " +
                   String((int)s_searchHits.size()) + " matches",
               2, true);
      y += 34;
      Ui::button(kMargin, y, 150, 44, "New search");
      addHit(kMargin, y, 150, 44, HIT_SEARCH_NEW);
      Ui::button(kMargin + 158, y, 150, 44, "< Prev");
      addHit(kMargin + 158, y, 150, 44, HIT_SEARCH_PREV);
      Ui::button(kMargin + 316, y, 150, 44, "Next >");
      addHit(kMargin + 316, y, 150, 44, HIT_SEARCH_NEXT);
      y += 56;
      const int16_t rowH = 72;
      int16_t bottom = Ui::H - Ui::NAV_BAR_H - 52;
      int perPage = (bottom - y) / rowH;
      if (perPage < 1) perPage = 1;
      int pages = s_searchHits.empty()
                      ? 1
                      : ((int)s_searchHits.size() + perPage - 1) / perPage;
      if (s_listPage >= pages) s_listPage = pages - 1;
      if (s_listPage < 0) s_listPage = 0;
      if (s_searchHits.empty())
        Ui::text(kMargin, y, "No matches. Try another word.", 1);
      for (int r = 0; r < perPage; r++) {
        int pos = s_listPage * perPage + r;
        if (pos >= (int)s_searchHits.size()) break;
        int16_t rowY = y + r * rowH;
        Ui::rect(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8,
                 pos == s_searchIdx);
        Ui::textWrapped(kMargin + 10, rowY + 8,
                        Ui::W - 2 * kMargin - 20,
                        truncStr(String(s_searchHits[pos].snippet.c_str()),
                                 150),
                        1);
        addHit(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8,
               HIT_SEARCH_ITEM, pos);
      }
      drawPageNav(Ui::H - Ui::NAV_BAR_H - 46, s_listPage, pages);
      break;
    }
    case RView::Shelves: {
      Ui::header("Shelves");
      int16_t y = Ui::CONTENT_Y + 52;
      Ui::button(kMargin, y, Ui::W - 2 * kMargin, 48, "New shelf");
      addHit(kMargin, y, Ui::W - 2 * kMargin, 48, HIT_SHELF_NEW);
      y += 60;
      const int16_t rowH = 62;
      int16_t bottom = Ui::H - Ui::NAV_BAR_H - 52;
      int perPage = (bottom - y) / rowH;
      if (perPage < 1) perPage = 1;
      int pages = s_shelves.empty()
                      ? 1
                      : ((int)s_shelves.size() + perPage - 1) / perPage;
      if (s_listPage >= pages) s_listPage = pages - 1;
      if (s_listPage < 0) s_listPage = 0;
      if (s_shelves.empty())
        Ui::textWrapped(kMargin, y, Ui::W - 2 * kMargin,
                        "No shelves yet. Make one (e.g. School, "
                        "Scripture, Fun), then assign books from "
                        "their details page.", 1);
      for (int r = 0; r < perPage; r++) {
        int pos = s_listPage * perPage + r;
        if (pos >= (int)s_shelves.size()) break;
        int16_t rowY = y + r * rowH;
        int count = 0;
        for (const auto &b : s_cachedList)
          if (b.shelf == s_shelves[pos]) count++;
        Ui::rect(kMargin, rowY, Ui::W - 2 * kMargin, rowH - 8, false);
        Ui::text(kMargin + 10, rowY + 8, truncStr(s_shelves[pos], 32),
                 2, true);
        Ui::text(kMargin + 10, rowY + 34,
                 String(count) + " books — tap to view", 1);
        Ui::text(Ui::W - kMargin - 34, rowY + 14, "X", 2, true);
        addHit(kMargin, rowY, Ui::W - 2 * kMargin - 52, rowH - 8,
               HIT_SHELF_ITEM, pos);
        addHit(Ui::W - kMargin - 52, rowY, 52, rowH - 8,
               HIT_SHELF_DEL, pos);
      }
      drawPageNav(Ui::H - Ui::NAV_BAR_H - 46, s_listPage, pages);
      break;
    }
    case RView::Words: drawWords(); break;
    case RView::WordDetail: drawWordDetail(); break;
  }
  bool full = s_fullRefreshPending;
  s_fullRefreshPending = false;
  Ui::refresh(full);
}

// Page-mode advance/retreat honouring the reading ruler: taps
// move the ruler line by line first; at the page edge the next
// tap turns the page and resets the ruler. Without the ruler
// this is the plain page turn. Returns true if anything moved.
bool rulerAdvance(bool forward) {
  if (s_scrollMode) {
    s_lineOffset += forward ? 2 : -2;
    clampOffset();
    notePageTurn();
    return true;
  }
  int page = s_linesPerPage > 0 ? s_lineOffset / s_linesPerPage : 0;
  if (s_settings.readerRuler) {
    int lastLine = s_linesPerPage - 1;
    int remaining = (int)s_lines.size() - s_lineOffset;
    if (remaining - 1 < lastLine) lastLine = remaining - 1;
    if (forward && s_rulerLine < lastLine) {
      s_rulerLine++;
      return true;
    }
    if (!forward && s_rulerLine > 0) {
      s_rulerLine--;
      return true;
    }
  }
  if (forward) {
    int next = (page + 1) * s_linesPerPage;
    if (next >= (int)s_lines.size() && s_lineOffset >= maxLineOffset())
      return false;
    s_lineOffset = next;
    s_rulerLine = 0;
  } else {
    if (page <= 0) return false;
    s_lineOffset = (page - 1) * s_linesPerPage;
    s_rulerLine = s_settings.readerRuler ? s_linesPerPage - 1 : 0;
  }
  clampOffset();
  notePageTurn();
  return true;
}

int readerTap(int16_t x, int16_t y, Settings &settings) {
  s_settings = settings;
  const Hit *hit = findHit(x, y);
  if (hit && s_view != RView::Reading && s_view != RView::HighlightPick) {
    Hit copy = *hit;
    return handleHit(copy, settings);
  }
  if (hit && s_view == RView::HighlightPick && hit->id == HIT_BACK_ROW) {
    Hit copy = *hit;
    return handleHit(copy, settings);
  }

  if (s_view == RView::HighlightPick && s_open) {
    int lineIdx = s_lineOffset +
                  (y - s_readingTextY) / (s_readingLineH > 0
                                               ? s_readingLineH : 20);
    if (lineIdx < s_lineOffset) lineIdx = s_lineOffset;
    if (lineIdx >= (int)s_lines.size())
      lineIdx = (int)s_lines.size() - 1;
    int off = lineIdx >= 0 && lineIdx < (int)s_lineCharOffsets.size()
                  ? s_lineCharOffsets[lineIdx] : currentCharOffset();
    int paraStart = off;
    s_pendingHighlight = paragraphAt(off, paraStart);
    s_pendingHighlightOffset = paraStart;
    s_kbPurpose = 1;
    s_kbTitle = "Add a note (optional)";
    s_kbText = "";
    goView(RView::Keyboard);
    return 1;
  }

  if (s_view == RView::Reading && s_open) {
    // Menu label / middle third opens the book menu.
    bool menuZone = (x >= Ui::W / 3 && x <= 2 * Ui::W / 3) ||
                    (y < Ui::CONTENT_Y + 44 && x > Ui::W - 140);
    if (menuZone) {
      flushReadingStats();
      saveProgress();
      s_view = RView::Menu;
      return 1;
    }
    if (s_scrollMode) {
      if (y < Ui::H / 3) rulerAdvance(false);
      else if (y > 2 * Ui::H / 3) rulerAdvance(true);
      else {
        flushReadingStats();
        s_view = RView::Menu;
        return 1;
      }
      return 1;
    }
    if (x < Ui::W / 3) {
      rulerAdvance(false);
      return 1;
    }
    if (x > 2 * Ui::W / 3) {
      rulerAdvance(true);
      return 1;
    }
    return 1;
  }
  return 0;
}

bool readerSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                 const Settings &settings) {
  (void)settings;
  int16_t dx = x2 - x1;
  int16_t dy = y2 - y1;
  if (s_view != RView::Reading) {
    // Vertical swipe pages library / sub-lists.
    if (dy < -kSwipeMinPx) { s_listPage++; return true; }
    if (dy > kSwipeMinPx) {
      if (s_listPage > 0) s_listPage--;
      return true;
    }
    return false;
  }
  if (!s_open) return false;
  if (s_scrollMode) {
    if (dy < -kSwipeMinPx) return rulerAdvance(true);
    if (dy > kSwipeMinPx) return rulerAdvance(false);
    return false;
  }
  if (dx < -kSwipeMinPx || dy < -kSwipeMinPx) return rulerAdvance(true);
  if (dx > kSwipeMinPx || dy > kSwipeMinPx) return rulerAdvance(false);
  return false;
}

void readerSetFontSize(uint8_t size) {
  if (size < 1) size = 1;
  if (size > 3) size = 3;
  s_fontSize = size;
  s_settings.fontSize = size;
  if (!s_open) return;
  int off = currentCharOffset();
  repaginate();
  jumpToCharOffset(off);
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
