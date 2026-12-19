#pragma once
//
// reader_features.h -- pure-logic helpers for the Apple-Books-style
// Reader upgrade: EPUB table-of-contents parsing, heading detection,
// in-book search, library metadata sorting/filtering, bookmarks,
// highlights export, reading streaks, an offline mini-dictionary,
// and justified-text spacing.
//
// Deliberately free of Arduino header / ESP-IDF: only std::string and
// std::vector, so this file compiles unchanged on the host for unit
// tests and on the ESP32-S3 firmware target. All offsets are byte
// offsets into UTF-8 text (charOffset), matching how the reader
// stores book text. Case folding is ASCII-only; non-ASCII bytes are
// passed through untouched so UTF-8 sequences are never split.
//

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace eink {
namespace readerfeat {

// ---------------------------------------------------------------- TOC

struct TocEntry {
  std::string title;
  size_t charOffset = 0;
};

// One entry from an EPUB navigation document. src is the href with
// any "#fragment" stripped, ready to match against spine filenames.
struct NavEntry {
  std::string title;
  std::string src;
};

// Parse an EPUB 2 NCX document:
//   <navPoint><navLabel><text>Title</text></navLabel>
//             <content src="chapter1.xhtml#top"/></navPoint>
// Nested navPoints are returned in document order (flattened).
// Namespace prefixes, entity references, and inner markup in titles
// are handled. Entries with an empty title or empty src are skipped.
std::vector<NavEntry> parseEpubNcx(const std::string &xml);

// Parse an EPUB 3 navigation document: every
//   <a href="chapter1.xhtml#top">Title</a>
// anchor with non-empty visible text is returned, in document order.
// Empty hrefs and fragment-only hrefs ("#top") are skipped; the
// fragment is stripped from the rest.
std::vector<NavEntry> parseEpubNav(const std::string &xml);

// Build a TOC from headings found in plain book text. A line counts
// as a heading when it is one of:
//   "Chapter N ..." / "CHAPTER ..."  (N = digits, a roman numeral,
//                                     or a number word like "One")
//   "Part N ..."                     (same numbering rules)
//   "# ..." / "## ..."               (markdown; hashes stripped)
//   a short ALL-CAPS line            (>= 3 letters, <= 60 chars,
//                                     not mostly digits)
// charOffset is the offset of the start of the heading's line.
// Entries are in document order, capped at maxEntries.
std::vector<TocEntry> tocFromHeadings(const std::string &text,
                                      size_t maxEntries = 200);

// Fallback TOC when no headings exist: `sections` entries evenly
// spaced by character offset, snapped to the nearest paragraph
// boundary (blank line) when one is reasonably close. Titles look
// like "Section 1 (0%)", "Section 2 (10%)", ... Empty (or
// whitespace-only) text, or sections <= 0, yields an empty vector.
std::vector<TocEntry> tocFallback(const std::string &text,
                                  int sections = 10);

// ------------------------------------------------------------- Search

struct SearchHit {
  size_t charOffset = 0;
  std::string snippet;
};

// ASCII case-insensitive substring search. Hits are non-overlapping
// and in document order, capped at maxHits. Each snippet is the
// whitespace-collapsed context around the match, with "..." marking
// truncated ends. An empty / whitespace-only query finds nothing.
std::vector<SearchHit> searchText(const std::string &text,
                                  const std::string &query,
                                  size_t maxHits = 200);

// Whitespace-collapsed, trimmed context window of +/- radius bytes
// around offset, with "..." added where the window was truncated
// (i.e. does not reach the start/end of the text).
std::string snippetAround(const std::string &text, size_t offset,
                          size_t radius = 60);

// ------------------------------------------------------------ Library

// Up to two cover initials: the first letters of the first two
// significant title words (skipping The/A/An). If the title yields
// nothing, the author's first+last initials are used instead.
// Returns "?" when neither gives a letter.
std::string initials(const std::string &title,
                     const std::string &author);

enum class BookStatus : uint8_t {
  WantToRead = 0,
  Reading = 1,
  Finished = 2
};

struct BookMeta {
  std::string filename;
  std::string title;
  std::string author;
  std::string shelf;
  BookStatus status = BookStatus::WantToRead;
  long lastOpened = 0;   // epoch seconds; 0 = never opened
  long added = 0;        // epoch seconds; 0 = unknown
  int progressPct = 0;   // 0..100
  bool onCard = true;
};

// Sort in place. mode: 0 = title A-Z (ASCII case-insensitive),
// 1 = recently opened first (never-opened last, ties by title),
// 2 = recently added first (ties by title). Unknown modes sort
// like mode 0.
void sortBookMetas(std::vector<BookMeta> &books, int mode);

// Indices (in input order) of the books matching a filter:
// 0 = all, 1 = reading, 2 = finished, 3 = want to read.
// shelf "" matches every shelf; otherwise the shelf must match
// exactly. Unknown filters behave like 0.
std::vector<size_t> filterBookMetas(const std::vector<BookMeta> &books,
                                    int filter,
                                    const std::string &shelf);

// ------------------------------------------------- Bookmarks / notes

struct Bookmark {
  size_t charOffset = 0;
  int pct = 0;  // 0..100, for display / export
  std::string snippet;
};

// Insert a bookmark keeping `marks` sorted by charOffset. Returns
// false (and changes nothing) when an existing bookmark is within
// 200 chars of the new one, so near-duplicates do not pile up.
bool addBookmark(std::vector<Bookmark> &marks, const Bookmark &mark);

struct Highlight {
  size_t charOffset = 0;
  std::string text;
  std::string note;
};

// Plain-text export of a book's highlights and bookmarks, each
// section sorted by position, e.g.:
//
//   The Great Gatsby
//   ================
//
//   Highlights (1)
//   --------------
//   - So we beat on, boats against the current...
//     Note: final line
//
//   Bookmarks (1)
//   -------------
//   - 42% -- <snippet>
std::string exportHighlights(const std::string &bookTitle,
                             const std::vector<Highlight> &highlights,
                             const std::vector<Bookmark> &bookmarks);

// ------------------------------------------------------------- Streak

struct DayStat {
  std::string date;  // "YYYY-MM-DD"
  int minutes = 0;
  int pages = 0;
};

// Current reading streak in days: consecutive days with minutes > 0
// ending today -- or ending yesterday when today has no minutes
// yet, since the streak is not broken until the day ends. Duplicate
// dates are summed; future dates are ignored; an unparsable
// todayKey yields 0.
int readingStreak(const std::vector<DayStat> &days,
                  const std::string &todayKey);

// --------------------------------------------------------- Dictionary

// Strip surrounding punctuation (quotes, brackets, dashes, curly
// quotes, ...) and lowercase ASCII letters. Internal apostrophes
// and hyphens survive: cleanWord("\"Don't,\"") == "don't".
std::string cleanWord(const std::string &raw);

// Unique cleaned words of length >= 3 found on a page, in the order
// they first appear, capped at maxWords. Pure numbers are skipped.
// Feeds the "tap a word to define it" picker.
std::vector<std::string> wordsOnPage(const std::string &pageText,
                                     size_t maxWords = 60);

// Look a word up in the small built-in offline dictionary of common
// difficult / literary words. The word is cleaned first, so case
// and surrounding punctuation do not matter, and simple inflections
// ("perplexed", "vividly", "lingering") resolve to the base word.
// Returns a pointer to a
// static definition string, or nullptr when the word is not in the
// dictionary.
const char *lookupWord(const std::string &word);

// ------------------------------------------------------------ Justify

// Pad a line to maxChars by distributing extra spaces between its
// words (existing runs of whitespace are normalised first). Lines
// that are already >= maxChars, empty, or a single word are
// returned as-is. Length is counted in UTF-8 code points.
std::string justifyLine(const std::string &line, size_t maxChars);

}  // namespace readerfeat
}  // namespace eink
