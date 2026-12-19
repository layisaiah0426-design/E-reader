#pragma once
//
// reader.h — Reader: EPUB/TXT books from the TF card, book download
// over WiFi to SD, page + scroll modes.
//
// Layout (locked): status bar on top, chapter/book title under it,
// reading text in the content area, "page % + time left" at the bottom
// of every reading page. Full refresh every 4th page turn
// (FULL_REFRESH_EVERY_N_TURNS in config.h).
//
// ---------------------------------------------------------------- EPUB LIMIT
// EPUB support in this build is PARTIAL, by design — stated honestly:
//   * The ZIP central directory is parsed and container.xml / OPF
//     manifest / spine are honoured, so multi-chapter books open in
//     the right order with chapter titles.
//   * STORED (method 0) ZIP entries are extracted fully.
//   * DEFLATED (method 8) entries are NOT supported: this Arduino
//     environment has no inflate library wired in, and no inflate
//     implementation is bundled here. If any content file the book
//     needs (container.xml, the OPF, or an XHTML chapter) is deflated,
//     readerOpenBook() returns false and the screen shows:
//       "This EPUB uses compression this build cannot open — convert to TXT"
//     Most EPUBs produced by real publishers/tools ARE deflated, so in
//     practice most EPUBs will hit this message until a miniz/inflate
//     implementation is added. TXT books always work. Do NOT claim full
//     EPUB support for this build.
// ---------------------------------------------------------------------------
//
// Progress is saved per book with Store::saveGame("reader:<filename>", ...)
// as JSON {"page":N,"line":N,"chapter":N,"pct":N} and restored on open.
// Reading speed estimate is 200 wpm (see readerMinutesLeft()).
//
// All drawing goes through Ui:: — no display.* / GxEPD2 calls here.
//

#include <Arduino.h>
#include <vector>
#include "types.h"
#include "data.h"

namespace eink {

// One book, on the card and/or hosted.
struct ReaderBook {
  String title;     // filename without extension, or EPUB <dc:title> if parsed
  String filename;  // basename only, e.g. "pride-and-prejudice.txt"
  bool isEpub = false;
  bool onCard = false;  // false = hosted only, needs download
  int progressPct = 0;  // 0-100, from saved progress (on-card books only)
};

// Scan BOOKS_DIR ("/books") on the SD card for .txt / .epub files and
// append hosted books from `hostedBooks` that are not yet on the card
// (onCard=false, with a Download button in the list). Returns the
// combined list; the same list is what readerDraw() shows and
// readerTap() hit-tests. Safe to call with no SD card present —
// returns only the hosted entries then.
std::vector<ReaderBook> readerListBooks(const std::vector<BookInfo> &hostedBooks);

// Load + paginate a book and restore its saved progress. Returns false
// if the file cannot be opened, or if an EPUB needs deflate support
// (see the EPUB LIMIT note above — the reason is shown on screen).
// The book must be on the card (onCard=true); use downloadBook() first
// for hosted-only books.
bool readerOpenBook(const ReaderBook &book, const Settings &settings);

// Save current page/line offset + chapter for the open book, then close.
void readerCloseBook();

// Draw the book list OR the current reading page (with status bar).
void readerDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);

// List tap: open a book / start a download / "Upload books" button
// (top of the list — upload your own .epub/.txt, see book_upload.h).
// Reading tap, page mode:
//   tap left third = previous page, right third = next page
//   (middle third is unhandled).
// Reading tap, scroll mode: tap top half = up 2 lines, bottom half =
//   down 2 lines.
// Returns 0 = unhandled, 1 = handled (redraw Reader),
// 2 = Upload books tapped (caller opens the upload screen; on exit
// it re-scans via readerListBooks so new books appear, no reboot).
int readerTap(int16_t x, int16_t y, const Settings &settings);

// Page mode: swipe left = next page, swipe right = previous page
// (vertical swipes work the same way). Scroll mode: swipe up/down
// moves 2 lines in the swipe direction. Swipes under 30 px are ignored.
// Returns true if the swipe was handled.
bool readerSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2, const Settings &settings);

// Change font size (1 small, 2 medium, 3 large) and repaginate the
// open book, keeping the same reading position (%).
void readerSetFontSize(uint8_t size);

// HTTP GET book.url over WiFi and stream it to the SD card at
// BOOKS_DIR + "/" + book.file, in 4 KB chunks (never loads the whole
// book into RAM). Shows progress via Ui::progressBar. Returns true
// only if the full file was written. Requires WiFi connected.
bool downloadBook(const BookInfo &book);

// Current reading state (empty / 0 when no book is open).
String readerCurrentTitle();
int readerPagePct();     // 0-100 through the open book
int readerMinutesLeft(); // words remaining at 200 wpm
bool readerIsOpen();

}  // namespace eink
