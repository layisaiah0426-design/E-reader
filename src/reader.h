#pragma once
//
// reader.h — Reader: Apple-Books-style library + reading for
// EPUB/TXT/PDF books on the TF card.
//
// Library (book list screen):
//   * Continue Reading card (most recent book, progress bar,
//     % + estimated minutes left), reading-goal header (minutes
//     today vs goal, pages today, streak days)
//   * List view or cover-grid view with real covers: a picture
//     chosen on the Upload page, else the EPUB's embedded cover
//     (JPEG/PNG decoded on-device, cached in /books/.covers/ —
//     see book_cover.h), else a grayscale initials placeholder
//   * Sort by title / recently opened / recently added; filter
//     All / Reading / Finished / Want to Read; shelves (named,
//     user-created collections, assign from book details)
//   * Per-book reading status, auto-Finished at the end, manual
//     toggle in book details. Tap a book to open, tap its ">"
//     (or cover "i") for details / status / shelf.
//   * Upload books (QR local upload page, see book_upload.h),
//     Saved words list.
//
// Reading page:
//   * Tap right/left or swipe to turn (page mode), tap/swipe for
//     endless Scroll mode. Tap the MIDDLE of the page for the
//     book menu (Apple Books style): Contents, Bookmarks,
//     Highlights & Notes, Search, Look up word, Appearance (Aa),
//     Book details, Library.
//   * Contents: EPUB NCX/nav table of contents when present,
//     else chapter titles, else detected headings (Chapter N,
//     ALL-CAPS, markdown), else evenly spaced sections.
//   * Bookmarks: multiple per book, page/% + snippet, tap to jump.
//   * Highlights: tap a line to highlight its paragraph, optional
//     short note on the on-screen keyboard; list per book, tap to
//     jump, export highlights+bookmarks as .txt to /books.
//     (Whole-paragraph only — precise text selection is not
//     practical with e-ink refresh; documented limit.)
//   * Search in book: on-screen keyboard, match count, results
//     with context snippets, tap to jump, prev/next match.
//   * Dictionary: tap a word from the current page (or type one)
//     for a definition from a small built-in offline wordlist
//     (original definitions, src/reader_features.cpp); unknown
//     words can be saved to a Saved words list on the card for
//     later lookup. No copyrighted dictionary is shipped.
//   * Appearance (Aa): font size, font family (Sans/Serif/Mono,
//     width-wrapped), line spacing, margins,
//     justification, theme (white / light grey / dark inverted),
//     page-turn flash on/off, page/scroll mode, reading goal,
//     dyslexia-friendly preset (wider letter/word spacing, bold
//     glyphs, wide line spacing/margins, left-aligned) and a
//     reading ruler (band on the current line; left/right taps
//     move it line by line, page turn at the page edges) —
//     persisted in Settings, applied live, also in Reader
//     per-app settings.
//   * Footer on every page: page % + time left (+ page x/y).
//
// Persistence: library metadata (status/shelf/last-opened/added/
// progress/est. minutes left), shelves, saved words and daily
// reading stats in /books/.library.json (NVS fallback);
// bookmarks/highlights per book in /books/.annotations/<stem>.json
// (NVS fallback). Progress also keeps the legacy per-book blob.
//
// EPUB: ZIP central directory, container/OPF manifest/spine,
// STORED + DEFLATED entries (src/inflate.*), chapter XHTML stripped
// to text, dc:title/dc:creator + cover metadata from the OPF,
// NCX/nav TOC; embedded JPEG/PNG cover extracted to
// /books/.covers/ on first list/open (interlaced/16-bit PNG
// keeps the placeholder).
// Other ZIP methods -> clear on-screen message.
// PDF: best-effort text extraction (src/pdf_text.*), cached in
// /books/.cache/; scanned/image PDFs and encrypted PDFs show a
// clear message (no decryption / DRM stripping).
//
// NOT possible on this hardware (documented, not faked): a book
// store, audiobooks (no speaker), colour covers/highlights
// (grayscale panel), iCloud-style sync.
//
// All drawing goes through Ui:: — no display.* / GxEPD2 calls here.
//

#include <Arduino.h>
#include <vector>
#include "types.h"
#include "data.h"

namespace eink {

// One book, on the card and/or hosted, with library metadata.
struct ReaderBook {
  String title;     // EPUB dc:title, else filename / "Title - Author"
  String author;    // EPUB dc:creator, else parsed from filename, else ""
  String filename;  // basename only, e.g. "pride-and-prejudice.txt"
  bool isEpub = false;
  bool isPdf = false;
  bool onCard = false;  // false = hosted only, needs download
  bool hasCoverMeta = false;  // EPUB declares a cover image
  bool hasCoverImage = false;  // cached cover in /books/.covers/
  int progressPct = 0;  // 0-100
  int estMinutesLeft = -1;  // -1 = unknown until opened once
  uint8_t status = 0;   // 0 Want to Read, 1 Reading, 2 Finished
  String shelf;         // "" = no shelf
  long lastOpened = 0;  // monotonic counter (no RTC epoch needed)
  long added = 0;       // file mtime if known, else first-seen counter
};

// Scan BOOKS_DIR ("/books") for .txt/.epub/.pdf, merge library
// metadata + hosted books not yet on the card, apply the saved
// sort/filter/shelf selection for display. Safe with no SD card.
std::vector<ReaderBook> readerListBooks(const std::vector<BookInfo> &hostedBooks);

// Load + paginate a book, restore progress, mark Reading (or
// Finished at the end), record last-opened for Continue Reading.
bool readerOpenBook(const ReaderBook &book, const Settings &settings);

// Save progress + reading stats, then close to the library.
void readerCloseBook();

// Sync the Reader's copy of Settings (appearance/library options
// may have changed in per-app settings while no book was open).
// Call before readerDraw; readerTap also syncs from its argument.
void readerSyncSettings(const Settings &settings);

// Tell the Reader today's date key ("YYYY-MM-DD") for reading
// goals/stats/streak. Call before readerDraw (sketch owns the date).
void readerSetTodayKey(const String &todayKey);

// Draw whichever Reader sub-screen is active: library, reading
// page, book menu, contents, bookmarks, highlights, search,
// keyboard, appearance, book details, shelves, saved words.
void readerDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);

// Tap handler for all Reader sub-screens. Settings is non-const:
// Appearance/library controls update + persist it live.
// Returns 0 = unhandled, 1 = handled (redraw Reader),
// 2 = Upload books tapped (caller opens the upload screen).
int readerTap(int16_t x, int16_t y, Settings &settings);

// Bottom-nav Back inside Reader: sub-screen -> menu/reading ->
// library. Returns true if handled internally (redraw Reader);
// false when already at the library (caller goes Home).
bool readerBack();

// Page/scroll swipes as before; in list sub-screens a vertical
// swipe pages the list. Returns true if handled.
bool readerSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2, const Settings &settings);

// Change font size (1 small, 2 medium, 3 large), repaginate,
// keep reading position.
void readerSetFontSize(uint8_t size);

// HTTP GET book.url over WiFi, stream to SD in 4 KB chunks.
bool downloadBook(const BookInfo &book);

// Current reading state (empty / 0 when no book is open).
String readerCurrentTitle();
int readerPagePct();     // 0-100 through the open book
int readerMinutesLeft(); // words remaining at 200 wpm
bool readerIsOpen();

}  // namespace eink
