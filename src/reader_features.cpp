#include "reader_features.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

// Pure-logic Reader helpers. See reader_features.h for the contract.
// No Arduino header, no platform calls: std::string / std::vector only,
// so the host unit tests exercise exactly what ships on device.

namespace eink {
namespace readerfeat {
namespace {

// ---------------------------------------------------------- ASCII bits

bool isSpace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
         c == '\v';
}
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }
char lowerChar(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}
char upperChar(char c) {
  return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
}

std::string lowerAscii(const std::string &s) {
  std::string out = s;
  for (char &c : out) c = lowerChar(c);
  return out;
}

std::string trim(const std::string &s) {
  size_t b = 0, e = s.size();
  while (b < e && isSpace(s[b])) ++b;
  while (e > b && isSpace(s[e - 1])) --e;
  return s.substr(b, e - b);
}

// Number of UTF-8 code points (continuation bytes are not counted).
size_t utf8Len(const std::string &s) {
  size_t n = 0;
  for (unsigned char c : s) {
    if ((c & 0xC0) != 0x80) ++n;
  }
  return n;
}

void appendUtf8(std::string &out, unsigned long cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

// Collapse every run of whitespace (including UTF-8 NBSP) to one
// space and trim the ends.
std::string collapseWhitespace(const std::string &s) {
  std::string out;
  out.reserve(s.size());
  bool pendingSpace = false;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (isSpace(s[i]) ||
        (c == 0xC2 && i + 1 < s.size() &&
         static_cast<unsigned char>(s[i + 1]) == 0xA0)) {
      pendingSpace = !out.empty();
      i += (c == 0xC2) ? 2 : 1;
      continue;
    }
    if (pendingSpace) {
      out += ' ';
      pendingSpace = false;
    }
    out += s[i];
    ++i;
  }
  return out;
}

std::vector<std::string> splitWords(const std::string &s) {
  std::vector<std::string> words;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && isSpace(s[i])) ++i;
    size_t b = i;
    while (i < s.size() && !isSpace(s[i])) ++i;
    if (i > b) words.push_back(s.substr(b, i - b));
  }
  return words;
}

// ------------------------------------------------------- XML utilities
//
// Just enough XML scanning for EPUB navigation documents: find tags
// by local name (namespace prefixes ignored), read attributes, and
// extract text content with entities decoded. Not a general parser.

// If s[pos] starts a decodable entity (&amp; &#233; &#xE9; ...),
// append its decoding to out and return the index just past ';'.
// Otherwise return std::string::npos.
size_t decodeEntityAt(const std::string &s, size_t pos, std::string &out) {
  if (pos >= s.size() || s[pos] != '&') return std::string::npos;
  size_t semi = s.find(';', pos + 1);
  if (semi == std::string::npos || semi - pos > 12) {
    return std::string::npos;
  }
  std::string body = s.substr(pos + 1, semi - pos - 1);
  if (body.empty()) return std::string::npos;
  if (body[0] == '#') {
    unsigned long cp = 0;
    bool any = false;
    size_t i = 1;
    int base = 10;
    if (i < body.size() && (body[i] == 'x' || body[i] == 'X')) {
      base = 16;
      ++i;
    }
    for (; i < body.size(); ++i) {
      char c = body[i];
      int v;
      if (isDigit(c)) v = c - '0';
      else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
      else return std::string::npos;
      if (v >= base) return std::string::npos;
      cp = cp * static_cast<unsigned long>(base) +
           static_cast<unsigned long>(v);
      any = true;
      if (cp > 0x10FFFF) return std::string::npos;
    }
    if (!any) return std::string::npos;
    if (cp == 0xA0) out += ' ';  // NBSP reads as a space in titles
    else appendUtf8(out, cp);
    return semi + 1;
  }
  const char *decoded = nullptr;
  if (body == "amp") decoded = "&";
  else if (body == "lt") decoded = "<";
  else if (body == "gt") decoded = ">";
  else if (body == "quot") decoded = "\"";
  else if (body == "apos") decoded = "'";
  else if (body == "nbsp") decoded = " ";
  if (decoded == nullptr) return std::string::npos;
  out += decoded;
  return semi + 1;
}

std::string decodeEntities(const std::string &s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '&') {
      size_t next = decodeEntityAt(s, i, out);
      if (next != std::string::npos) {
        i = next;
        continue;
      }
    }
    out += s[i];
    ++i;
  }
  return out;
}

// Visible text of an XML fragment: tags removed, entities decoded,
// whitespace collapsed.
std::string extractText(const std::string &inner) {
  std::string out;
  out.reserve(inner.size());
  for (size_t i = 0; i < inner.size();) {
    if (inner[i] == '<') {
      // Skip the tag, respecting quoted attribute values.
      char quote = 0;
      ++i;
      while (i < inner.size()) {
        char c = inner[i++];
        if (quote != 0) {
          if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
          quote = c;
        } else if (c == '>') {
          break;
        }
      }
      out += ' ';
      continue;
    }
    if (inner[i] == '&') {
      size_t next = decodeEntityAt(inner, i, out);
      if (next != std::string::npos) {
        i = next;
        continue;
      }
    }
    out += inner[i];
    ++i;
  }
  return collapseWhitespace(out);
}

struct Tag {
  size_t pos = 0;   // index of '<'
  size_t end = 0;   // index just past '>'
  std::string name; // lowercased local name (prefix stripped)
  std::string raw;  // everything between '<' and '>'
  bool closing = false;
};

// Find the next real tag at or after `from`. Comments, processing
// instructions, and declarations are skipped; a stray '<' in text
// is not a tag.
bool nextTag(const std::string &xml, size_t from, Tag &tag) {
  size_t i = from;
  while (true) {
    size_t lt = xml.find('<', i);
    if (lt == std::string::npos || lt + 1 >= xml.size()) return false;
    char c = xml[lt + 1];
    if (c == '!' || c == '?') {
      // Comment / CDATA / PI / doctype: skip to its terminator.
      std::string terminator = "-->";
      if (xml.compare(lt, 4, "<!--") != 0) {
        terminator = (c == '?') ? "?>" : ">";
        if (xml.compare(lt, 9, "<![CDATA[") == 0) terminator = "]]>";
      }
      size_t close = xml.find(terminator, lt + 2);
      if (close == std::string::npos) return false;
      i = close + terminator.size();
      continue;
    }
    bool closing = (c == '/');
    size_t nameBegin = lt + (closing ? 2 : 1);
    if (nameBegin >= xml.size() ||
        !(isAlpha(xml[nameBegin]) || xml[nameBegin] == '_')) {
      i = lt + 1;
      continue;
    }
    size_t nameEnd = nameBegin;
    while (nameEnd < xml.size() &&
           (isAlnum(xml[nameEnd]) || xml[nameEnd] == '_' ||
            xml[nameEnd] == '-' || xml[nameEnd] == '.' ||
            xml[nameEnd] == ':')) {
      ++nameEnd;
    }
    // Find '>' respecting quoted attribute values.
    char quote = 0;
    size_t gt = nameEnd;
    for (; gt < xml.size(); ++gt) {
      char ch = xml[gt];
      if (quote != 0) {
        if (ch == quote) quote = 0;
      } else if (ch == '"' || ch == '\'') {
        quote = ch;
      } else if (ch == '>') {
        break;
      }
    }
    if (gt >= xml.size()) return false;
    std::string fullName = xml.substr(nameBegin, nameEnd - nameBegin);
    size_t colon = fullName.rfind(':');
    tag.pos = lt;
    tag.end = gt + 1;
    tag.name = lowerAscii(colon == std::string::npos
                              ? fullName
                              : fullName.substr(colon + 1));
    tag.raw = xml.substr(lt + 1, gt - lt - 1);
    tag.closing = closing;
    return true;
  }
}

bool findTag(const std::string &xml, const char *name, bool closing,
             size_t from, size_t bound, Tag &tag) {
  size_t i = from;
  while (nextTag(xml, i, tag)) {
    if (tag.pos >= bound) return false;
    if (tag.name == name && tag.closing == closing) return true;
    i = tag.end;
  }
  return false;
}

// Attribute value from a tag's raw text, entity-decoded and trimmed.
// Matches by local name, so xlink:href answers to "href".
// Returns false when the attribute is absent.
bool getAttribute(const std::string &raw, const char *want,
                  std::string &value) {
  size_t i = 0;
  // Skip the tag name itself.
  while (i < raw.size() && !isSpace(raw[i]) && raw[i] != '/') ++i;
  while (i < raw.size()) {
    while (i < raw.size() && (isSpace(raw[i]) || raw[i] == '/')) ++i;
    if (i >= raw.size()) break;
    size_t nameBegin = i;
    while (i < raw.size() && !isSpace(raw[i]) && raw[i] != '=' &&
           raw[i] != '/') {
      ++i;
    }
    std::string name = raw.substr(nameBegin, i - nameBegin);
    size_t colon = name.rfind(':');
    if (colon != std::string::npos) name = name.substr(colon + 1);
    while (i < raw.size() && isSpace(raw[i])) ++i;
    std::string val;
    if (i < raw.size() && raw[i] == '=') {
      ++i;
      while (i < raw.size() && isSpace(raw[i])) ++i;
      if (i < raw.size() && (raw[i] == '"' || raw[i] == '\'')) {
        char quote = raw[i++];
        size_t vBegin = i;
        while (i < raw.size() && raw[i] != quote) ++i;
        val = raw.substr(vBegin, i - vBegin);
        if (i < raw.size()) ++i;  // closing quote
      } else {
        size_t vBegin = i;
        while (i < raw.size() && !isSpace(raw[i]) && raw[i] != '/') ++i;
        val = raw.substr(vBegin, i - vBegin);
      }
    }
    if (lowerAscii(name) == want) {
      value = trim(decodeEntities(val));
      return true;
    }
  }
  return false;
}

std::string stripFragment(const std::string &href) {
  size_t hash = href.find('#');
  return trim(hash == std::string::npos ? href : href.substr(0, hash));
}

void pushNav(std::vector<NavEntry> &out, const std::string &title,
             const std::string &href) {
  std::string src = stripFragment(href);
  if (title.empty() || src.empty()) return;
  if (!out.empty() && out.back().title == title &&
      out.back().src == src) {
    return;  // exact consecutive duplicate
  }
  NavEntry entry;
  entry.title = title;
  entry.src = src;
  out.push_back(entry);
}

}  // namespace

std::vector<NavEntry> parseEpubNcx(const std::string &xml) {
  std::vector<NavEntry> out;
  Tag navPoint;
  size_t from = 0;
  while (findTag(xml, "navpoint", false, from, xml.size(), navPoint)) {
    // This entry's label/content live before the next navPoint
    // (which, for a nested TOC, is its first child or sibling).
    Tag next;
    size_t bound = xml.size();
    if (findTag(xml, "navpoint", false, navPoint.end, xml.size(),
                next)) {
      bound = next.pos;
    }
    std::string title;
    Tag textTag;
    if (findTag(xml, "text", false, navPoint.end, bound, textTag)) {
      Tag textClose;
      size_t innerEnd = bound;
      if (findTag(xml, "text", true, textTag.end, bound, textClose)) {
        innerEnd = textClose.pos;
      }
      title = extractText(
          xml.substr(textTag.end, innerEnd - textTag.end));
    }
    std::string src;
    Tag contentTag;
    if (findTag(xml, "content", false, navPoint.end, bound,
                contentTag)) {
      getAttribute(contentTag.raw, "src", src);
    }
    pushNav(out, title, src);
    from = navPoint.end;
  }
  return out;
}

std::vector<NavEntry> parseEpubNav(const std::string &xml) {
  std::vector<NavEntry> out;
  Tag anchor;
  size_t from = 0;
  while (findTag(xml, "a", false, from, xml.size(), anchor)) {
    std::string href;
    if (getAttribute(anchor.raw, "href", href)) {
      Tag close;
      size_t innerEnd = xml.size();
      if (findTag(xml, "a", true, anchor.end, xml.size(), close)) {
        innerEnd = close.pos;
      }
      std::string title =
          extractText(xml.substr(anchor.end, innerEnd - anchor.end));
      pushNav(out, title, href);
    }
    from = anchor.end;
  }
  return out;
}

// ------------------------------------------------------- Heading rules

namespace {

bool isNumberWord(const std::string &lower) {
  static const char *const kWords[] = {
      "one",    "two",     "three",   "four",    "five",    "six",
      "seven",  "eight",   "nine",    "ten",     "eleven",  "twelve",
      "thirteen", "fourteen", "fifteen", "sixteen", "seventeen",
      "eighteen", "nineteen", "twenty", "thirty", "forty",  "fifty",
      "sixty",  "seventy", "eighty",  "ninety",  "hundred", "first",
      "second", "third",   "fourth",  "fifth",   "sixth",   "seventh",
      "eighth", "ninth",   "tenth",   "eleventh", "twelfth", "final",
      "last"};
  for (const char *w : kWords) {
    if (lower == w) return true;
  }
  return false;
}

std::string encodeRoman(int value) {
  static const struct {
    int value;
    const char *glyphs;
  } kTable[] = {{1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"},
                {100, "C"},  {90, "XC"},  {50, "L"},  {40, "XL"},
                {10, "X"},   {9, "IX"},   {5, "V"},   {4, "IV"},
                {1, "I"}};
  std::string out;
  for (const auto &row : kTable) {
    while (value >= row.value) {
      out += row.glyphs;
      value -= row.value;
    }
  }
  return out;
}

// Strict roman-numeral check: parse, re-encode, compare. Rejects
// ordinary words that merely consist of roman letters ("civil").
bool isRomanNumeral(const std::string &token) {
  if (token.empty() || token.size() > 15) return false;
  std::string upper;
  for (char c : token) {
    char u = upperChar(c);
    if (std::string("IVXLCDM").find(u) == std::string::npos) {
      return false;
    }
    upper += u;
  }
  auto glyphValue = [](char c) {
    switch (c) {
      case 'I': return 1;
      case 'V': return 5;
      case 'X': return 10;
      case 'L': return 50;
      case 'C': return 100;
      case 'D': return 500;
      default: return 1000;  // M
    }
  };
  int total = 0;
  for (size_t i = 0; i < upper.size(); ++i) {
    int v = glyphValue(upper[i]);
    if (i + 1 < upper.size() && glyphValue(upper[i + 1]) > v) {
      total -= v;
    } else {
      total += v;
    }
  }
  return total >= 1 && total <= 3999 && encodeRoman(total) == upper;
}

// "Chapter 3", "CHAPTER IV: The Return", "Part One", ... The number
// token must be digits, a roman numeral, or a number word, and any
// trailing title must start capitalised or after punctuation, so a
// body sentence like "Chapter 3 describes ..." does not match.
bool isChapterOrPartLine(const std::string &trimmed) {
  if (utf8Len(trimmed) > 100) return false;
  std::string lower = lowerAscii(trimmed);
  size_t i = 0;
  if (lower.compare(0, 7, "chapter") == 0) i = 7;
  else if (lower.compare(0, 4, "part") == 0) i = 4;
  else return false;
  if (i >= trimmed.size() ||
      (trimmed[i] != ' ' && trimmed[i] != '\t')) {
    return false;
  }
  while (i < trimmed.size() &&
         (trimmed[i] == ' ' || trimmed[i] == '\t')) {
    ++i;
  }
  size_t tokenBegin = i;
  while (i < trimmed.size() && isAlnum(trimmed[i])) ++i;
  if (i == tokenBegin) return false;
  std::string token = trimmed.substr(tokenBegin, i - tokenBegin);
  bool allDigits = true;
  for (char c : token) allDigits = allDigits && isDigit(c);
  if (!allDigits && !isNumberWord(lowerAscii(token)) &&
      !isRomanNumeral(token)) {
    return false;
  }
  if (i >= trimmed.size()) return true;  // bare "Chapter 3"
  char next = trimmed[i];
  if (next == ':' || next == '.' || next == '-' || next == ')' ||
      next == ']') {
    return true;
  }
  if (next == ' ' || next == '\t') {
    while (i < trimmed.size() &&
           (trimmed[i] == ' ' || trimmed[i] == '\t')) {
      ++i;
    }
    if (i >= trimmed.size()) return true;
    char c = trimmed[i];
    if ((c >= 'A' && c <= 'Z') || isDigit(c) || c == '"' ||
        c == '\'' || static_cast<unsigned char>(c) >= 0x80) {
      return true;
    }
    // "Chapter one hundred ..." -- number-word continuation.
    size_t wordBegin = i;
    while (i < trimmed.size() && isAlpha(trimmed[i])) ++i;
    return isNumberWord(
        lowerAscii(trimmed.substr(wordBegin, i - wordBegin)));
  }
  return false;
}

// "# Title" / "## Title"; on match, titleOut is the bare title.
bool markdownHeading(const std::string &trimmed, std::string &titleOut) {
  size_t hashes = 0;
  while (hashes < trimmed.size() && trimmed[hashes] == '#') ++hashes;
  if (hashes < 1 || hashes > 2) return false;
  if (hashes >= trimmed.size() ||
      (trimmed[hashes] != ' ' && trimmed[hashes] != '\t')) {
    return false;
  }
  std::string title = trim(trimmed.substr(hashes));
  while (!title.empty() && title.back() == '#') title.pop_back();
  title = trim(title);
  if (title.empty()) return false;
  titleOut = title;
  return true;
}

bool isAllCapsHeading(const std::string &trimmed) {
  if (utf8Len(trimmed) > 60) return false;
  if (!trimmed.empty() &&
      (trimmed.back() == ',' || trimmed.back() == ';')) {
    return false;  // sentence fragment, not a heading
  }
  int letters = 0, digits = 0, nonSpace = 0, longestWord = 0, run = 0;
  for (char c : trimmed) {
    if (isSpace(c)) {
      run = 0;
      continue;
    }
    ++nonSpace;
    if (c >= 'A' && c <= 'Z') {
      ++letters;
      longestWord = std::max(longestWord, ++run);
    } else if (c >= 'a' && c <= 'z') {
      return false;  // any lowercase letter disqualifies
    } else if (isDigit(c)) {
      ++digits;
      run = 0;
    } else {
      run = 0;
    }
  }
  return letters >= 3 && longestWord >= 2 && digits < letters &&
         letters * 2 >= nonSpace;
}

}  // namespace

std::vector<TocEntry> tocFromHeadings(const std::string &text,
                                      size_t maxEntries) {
  std::vector<TocEntry> out;
  if (maxEntries == 0) return out;
  size_t lineStart = 0;
  while (lineStart <= text.size()) {
    size_t nl = text.find('\n', lineStart);
    size_t lineEnd = (nl == std::string::npos) ? text.size() : nl;
    std::string trimmed =
        trim(text.substr(lineStart, lineEnd - lineStart));
    if (!trimmed.empty()) {
      std::string title;
      bool heading = markdownHeading(trimmed, title);
      if (!heading && (isChapterOrPartLine(trimmed) ||
                       isAllCapsHeading(trimmed))) {
        title = trimmed;
        heading = true;
      }
      if (heading &&
          (out.empty() || out.back().charOffset != lineStart)) {
        TocEntry entry;
        entry.title = title;
        entry.charOffset = lineStart;
        out.push_back(entry);
        if (out.size() >= maxEntries) break;
      }
    }
    if (nl == std::string::npos) break;
    lineStart = nl + 1;
  }
  return out;
}

std::vector<TocEntry> tocFallback(const std::string &text,
                                  int sections) {
  std::vector<TocEntry> out;
  if (sections <= 0 || trim(text).empty()) return out;
  const size_t size = text.size();

  // Paragraph starts: offset 0 plus the first character after each
  // blank line.
  std::vector<size_t> boundaries;
  boundaries.push_back(0);
  for (size_t i = 0; i < size; ++i) {
    if (text[i] != '\n') continue;
    size_t j = i + 1;
    while (j < size &&
           (text[j] == ' ' || text[j] == '\t' || text[j] == '\r')) {
      ++j;
    }
    if (j < size && text[j] == '\n') {
      size_t start = j + 1;
      while (start < size && isSpace(text[start])) ++start;
      if (start < size) boundaries.push_back(start);
      i = j;
    }
  }

  const size_t sectionLen = size / static_cast<size_t>(sections);
  for (int s = 0; s < sections; ++s) {
    size_t target = size * static_cast<size_t>(s) /
                    static_cast<size_t>(sections);
    // Nearest paragraph boundary, if one is within half a section;
    // otherwise the exact fraction, nudged to a word boundary.
    size_t best = boundaries.front();
    size_t bestDist = target > best ? target - best : best - target;
    for (size_t b : boundaries) {
      size_t dist = target > b ? target - b : b - target;
      if (dist < bestDist) {
        best = b;
        bestDist = dist;
      }
    }
    size_t offset;
    if (s == 0) {
      offset = 0;
    } else if (bestDist <= sectionLen / 2 + 1) {
      offset = best;
    } else {
      offset = target;
      while (offset < size && !isSpace(text[offset])) ++offset;
      while (offset < size && isSpace(text[offset])) ++offset;
      if (offset >= size) offset = target;
    }
    if (!out.empty() && offset <= out.back().charOffset) {
      // Keep offsets strictly increasing: take the next paragraph
      // boundary, or step one char past the previous entry.
      size_t next = size;
      for (size_t b : boundaries) {
        if (b > out.back().charOffset) {
          next = b;
          break;
        }
      }
      offset = (next < size) ? next : out.back().charOffset + 1;
      if (offset >= size) break;
    }
    TocEntry entry;
    size_t pct = size == 0 ? 0 : (offset * 100) / size;
    entry.title = "Section " + std::to_string(out.size() + 1) + " (" +
                  std::to_string(pct) + "%)";
    entry.charOffset = offset;
    out.push_back(entry);
  }
  return out;
}

// ------------------------------------------------------------- Search

namespace {

std::string snippetRange(const std::string &text, size_t start,
                         size_t end) {
  if (start > text.size()) start = text.size();
  if (end > text.size()) end = text.size();
  if (end < start) end = start;
  std::string body =
      collapseWhitespace(text.substr(start, end - start));
  std::string out;
  if (start > 0) out += "...";
  out += body;
  if (end < text.size()) out += "...";
  return out;
}

}  // namespace

std::string snippetAround(const std::string &text, size_t offset,
                          size_t radius) {
  if (text.empty()) return "";
  if (offset > text.size()) offset = text.size();
  size_t start = offset > radius ? offset - radius : 0;
  size_t end = std::min(text.size(), offset + radius);
  return snippetRange(text, start, end);
}

std::vector<SearchHit> searchText(const std::string &text,
                                  const std::string &query,
                                  size_t maxHits) {
  std::vector<SearchHit> hits;
  std::string needle = trim(query);
  if (needle.empty() || maxHits == 0 ||
      needle.size() > text.size()) {
    return hits;
  }
  for (size_t i = 0; i + needle.size() <= text.size();) {
    bool match = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      if (lowerChar(text[i + j]) != lowerChar(needle[j])) {
        match = false;
        break;
      }
    }
    if (!match) {
      ++i;
      continue;
    }
    SearchHit hit;
    hit.charOffset = i;
    size_t start = i > 60 ? i - 60 : 0;
    size_t end = std::min(text.size(), i + needle.size() + 60);
    hit.snippet = snippetRange(text, start, end);
    hits.push_back(hit);
    if (hits.size() >= maxHits) break;
    i += needle.size();  // non-overlapping hits
  }
  return hits;
}

// ------------------------------------------------------------ Library

namespace {

// First letter of a word as a (possibly multi-byte) string, or ""
// when the word starts with a digit or has no letter at all.
std::string wordInitial(const std::string &word) {
  for (size_t i = 0; i < word.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(word[i]);
    if (isAlpha(word[i])) {
      return std::string(1, upperChar(word[i]));
    }
    if (isDigit(word[i])) return "";  // "1984" gives no initial
    if (c >= 0xC2) {
      // A UTF-8 letter: take the whole code point, unchanged.
      size_t len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : 2;
      if (i + len <= word.size()) return word.substr(i, len);
      return "";
    }
    // ASCII punctuation (quotes, brackets): keep scanning.
  }
  return "";
}

std::string lettersOnlyLower(const std::string &word) {
  std::string out;
  for (char c : word) {
    if (isAlpha(c)) out += lowerChar(c);
  }
  return out;
}

int compareTitleCI(const std::string &a, const std::string &b) {
  size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    char ca = lowerChar(a[i]), cb = lowerChar(b[i]);
    if (ca != cb) return ca < cb ? -1 : 1;
  }
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  if (a != b) return a < b ? -1 : 1;  // deterministic final tie
  return 0;
}

bool bookTitleLess(const BookMeta &a, const BookMeta &b) {
  int byTitle = compareTitleCI(a.title, b.title);
  if (byTitle != 0) return byTitle < 0;
  return a.filename < b.filename;
}

}  // namespace

std::string initials(const std::string &title,
                     const std::string &author) {
  std::string out;
  for (const std::string &word : splitWords(title)) {
    std::string bare = lettersOnlyLower(word);
    if (bare == "the" || bare == "a" || bare == "an") continue;
    std::string initial = wordInitial(word);
    if (initial.empty()) continue;
    out += initial;
    if (utf8Len(out) >= 2) return out;
  }
  if (!out.empty()) return out;

  std::vector<std::string> authorInitials;
  for (const std::string &word : splitWords(author)) {
    std::string initial = wordInitial(word);
    if (!initial.empty()) authorInitials.push_back(initial);
  }
  if (authorInitials.empty()) return "?";
  if (authorInitials.size() == 1) return authorInitials.front();
  return authorInitials.front() + authorInitials.back();
}

void sortBookMetas(std::vector<BookMeta> &books, int mode) {
  if (mode == 1 || mode == 2) {
    std::stable_sort(books.begin(), books.end(),
                     [mode](const BookMeta &a, const BookMeta &b) {
                       long ka = (mode == 1) ? a.lastOpened : a.added;
                       long kb = (mode == 1) ? b.lastOpened : b.added;
                       // Never-opened / unknown (<= 0) sorts last.
                       if ((ka > 0) != (kb > 0)) return ka > 0;
                       if (ka != kb) return ka > kb;
                       return bookTitleLess(a, b);
                     });
  } else {
    std::stable_sort(books.begin(), books.end(), bookTitleLess);
  }
}

std::vector<size_t> filterBookMetas(const std::vector<BookMeta> &books,
                                    int filter,
                                    const std::string &shelf) {
  std::vector<size_t> out;
  for (size_t i = 0; i < books.size(); ++i) {
    const BookMeta &book = books[i];
    bool statusOk = true;
    if (filter == 1) statusOk = book.status == BookStatus::Reading;
    else if (filter == 2) statusOk = book.status == BookStatus::Finished;
    else if (filter == 3) statusOk = book.status == BookStatus::WantToRead;
    if (!statusOk) continue;
    if (!shelf.empty() && book.shelf != shelf) continue;
    out.push_back(i);
  }
  return out;
}

// ------------------------------------------------- Bookmarks / notes

bool addBookmark(std::vector<Bookmark> &marks, const Bookmark &mark) {
  for (const Bookmark &existing : marks) {
    size_t diff = existing.charOffset > mark.charOffset
                      ? existing.charOffset - mark.charOffset
                      : mark.charOffset - existing.charOffset;
    if (diff < 200) return false;
  }
  Bookmark entry = mark;
  entry.pct = std::max(0, std::min(100, entry.pct));
  auto at = std::lower_bound(
      marks.begin(), marks.end(), entry.charOffset,
      [](const Bookmark &b, size_t offset) {
        return b.charOffset < offset;
      });
  marks.insert(at, entry);
  return true;
}

std::string exportHighlights(const std::string &bookTitle,
                             const std::vector<Highlight> &highlights,
                             const std::vector<Bookmark> &bookmarks) {
  std::vector<Highlight> sortedHighlights;
  for (const Highlight &h : highlights) {
    if (!trim(h.text).empty() || !trim(h.note).empty()) {
      sortedHighlights.push_back(h);
    }
  }
  std::stable_sort(sortedHighlights.begin(), sortedHighlights.end(),
                   [](const Highlight &a, const Highlight &b) {
                     return a.charOffset < b.charOffset;
                   });
  std::vector<Bookmark> sortedBookmarks = bookmarks;
  std::stable_sort(sortedBookmarks.begin(), sortedBookmarks.end(),
                   [](const Bookmark &a, const Bookmark &b) {
                     return a.charOffset < b.charOffset;
                   });

  std::string title = trim(bookTitle);
  if (title.empty()) title = "Untitled";
  std::string out = title + "\n";
  out.append(utf8Len(title), '=');
  out += "\n\nHighlights (" +
         std::to_string(sortedHighlights.size()) +
         ")\n--------------\n";
  if (sortedHighlights.empty()) {
    out += "No highlights.\n";
  } else {
    for (const Highlight &h : sortedHighlights) {
      if (!trim(h.text).empty()) out += "- " + trim(h.text) + "\n";
      if (!trim(h.note).empty()) {
        out += "  Note: " + trim(h.note) + "\n";
      }
    }
  }
  out += "\nBookmarks (" + std::to_string(sortedBookmarks.size()) +
         ")\n-------------\n";
  if (sortedBookmarks.empty()) {
    out += "No bookmarks.\n";
  } else {
    for (const Bookmark &b : sortedBookmarks) {
      int pct = std::max(0, std::min(100, b.pct));
      out += "- " + std::to_string(pct) + "%";
      std::string snippet = collapseWhitespace(b.snippet);
      if (!snippet.empty()) out += " -- " + snippet;
      out += "\n";
    }
  }
  return out;
}

// ------------------------------------------------------------- Streak

namespace {

bool isLeapYear(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

int daysInMonth(int year, int month) {
  static const int kDays[] = {31, 28, 31, 30, 31, 30,
                              31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  if (month == 2 && isLeapYear(year)) return 29;
  return kDays[month - 1];
}

// Days since 1970-01-01 for a civil date (proleptic Gregorian).
// Standard era-based conversion; exact across month/year/leap
// boundaries, which is all the streak math needs.
long daysFromCivil(int year, int month, int day) {
  long y = year - (month <= 2 ? 1 : 0);
  long era = (y >= 0 ? y : y - 399) / 400;
  long yoe = y - era * 400;                             // [0, 399]
  long mp = (month + 9) % 12;                           // Mar=0..Feb=11
  long doy = (153 * mp + 2) / 5 + day - 1;              // [0, 365]
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;     // [0, 146096]
  return era * 146097 + doe - 719468;
}

// Parse "YYYY-MM-DD" into a serial day; false when unparsable or
// the date does not exist (e.g. 2026-02-30).
bool parseDateKey(const std::string &key, long &serial) {
  int parts[3] = {0, 0, 0};
  size_t i = 0;
  for (int p = 0; p < 3; ++p) {
    if (i >= key.size() || !isDigit(key[i])) return false;
    int value = 0, digits = 0;
    while (i < key.size() && isDigit(key[i])) {
      value = value * 10 + (key[i] - '0');
      ++i;
      if (++digits > 4) return false;
    }
    parts[p] = value;
    if (p < 2) {
      if (i >= key.size() || key[i] != '-') return false;
      ++i;
    }
  }
  if (i != key.size()) return false;
  int year = parts[0], month = parts[1], day = parts[2];
  if (year < 1 || month < 1 || month > 12 || day < 1 ||
      day > daysInMonth(year, month)) {
    return false;
  }
  serial = daysFromCivil(year, month, day);
  return true;
}

}  // namespace

int readingStreak(const std::vector<DayStat> &days,
                  const std::string &todayKey) {
  long today = 0;
  if (!parseDateKey(trim(todayKey), today)) return 0;
  std::map<long, int> minutesByDay;
  for (const DayStat &day : days) {
    long serial = 0;
    if (parseDateKey(trim(day.date), serial) && serial <= today) {
      minutesByDay[serial] += day.minutes;  // duplicates summed
    }
  }
  auto readOn = [&minutesByDay](long serial) {
    auto it = minutesByDay.find(serial);
    return it != minutesByDay.end() && it->second > 0;
  };
  // Today counts when it has minutes; otherwise the streak may
  // still be alive from yesterday until today ends.
  long cursor = readOn(today) ? today : today - 1;
  int streak = 0;
  while (readOn(cursor)) {
    ++streak;
    --cursor;
  }
  return streak;
}

// --------------------------------------------------------- Dictionary

namespace {

// Common UTF-8 punctuation that can hug a word: curly quotes,
// guillemets, ellipsis, em/en dashes, bullets, inverted marks, NBSP.
const char *const kUtf8Punctuation[] = {
    "\xE2\x80\x9C", "\xE2\x80\x9D",  // left/right double quote
    "\xE2\x80\x98", "\xE2\x80\x99",  // left/right single quote
    "\xC2\xAB",     "\xC2\xBB",      // guillemets
    "\xE2\x80\xA6",                  // ellipsis
    "\xE2\x80\x94", "\xE2\x80\x93",  // em dash, en dash
    "\xE2\x80\xA2",                  // bullet
    "\xC2\xA1",     "\xC2\xBF",      // inverted ! and ?
    "\xC2\xA0",                      // NBSP
};

bool startsWithUtf8Punct(const std::string &s, size_t &len) {
  for (const char *p : kUtf8Punctuation) {
    size_t n = std::string(p).size();
    if (s.size() >= n && s.compare(0, n, p) == 0) {
      len = n;
      return true;
    }
  }
  return false;
}

bool endsWithUtf8Punct(const std::string &s, size_t &len) {
  for (const char *p : kUtf8Punctuation) {
    size_t n = std::string(p).size();
    if (s.size() >= n && s.compare(s.size() - n, n, p) == 0) {
      len = n;
      return true;
    }
  }
  return false;
}

}  // namespace

std::string cleanWord(const std::string &raw) {
  std::string s = raw;
  bool changed = true;
  while (changed && !s.empty()) {
    changed = false;
    size_t len = 0;
    if (!s.empty() &&
        (isSpace(s.front()) ||
         (!isAlnum(s.front()) &&
          static_cast<unsigned char>(s.front()) < 0x80))) {
      s.erase(s.begin());
      changed = true;
    } else if (startsWithUtf8Punct(s, len)) {
      s.erase(0, len);
      changed = true;
    }
    if (!s.empty() &&
        (isSpace(s.back()) ||
         (!isAlnum(s.back()) &&
          static_cast<unsigned char>(s.back()) < 0x80))) {
      s.pop_back();
      changed = true;
    } else if (endsWithUtf8Punct(s, len)) {
      s.erase(s.size() - len);
      changed = true;
    }
  }
  for (char &c : s) c = lowerChar(c);
  return s;
}

std::vector<std::string> wordsOnPage(const std::string &pageText,
                                     size_t maxWords) {
  std::vector<std::string> out;
  if (maxWords == 0) return out;
  std::set<std::string> seen;
  for (const std::string &raw : splitWords(pageText)) {
    std::string word = cleanWord(raw);
    if (utf8Len(word) < 3) continue;
    bool hasLetter = false;
    for (char c : word) {
      if (isAlpha(c) || static_cast<unsigned char>(c) >= 0x80) {
        hasLetter = true;
        break;
      }
    }
    if (!hasLetter) continue;  // page numbers, dates, ...
    if (!seen.insert(word).second) continue;
    out.push_back(word);
    if (out.size() >= maxWords) break;
  }
  return out;
}

// ------------------------------------------------------------ Justify

std::string justifyLine(const std::string &line, size_t maxChars) {
  std::vector<std::string> words = splitWords(line);
  if (words.size() < 2) return line;

  size_t indent = 0;
  while (indent < line.size() &&
         (line[indent] == ' ' || line[indent] == '\t')) {
    ++indent;
  }
  size_t normalized = indent + words.size() - 1;  // single spaces
  for (const std::string &word : words) normalized += utf8Len(word);
  if (normalized >= maxChars) return line;

  size_t extra = maxChars - normalized;
  size_t gaps = words.size() - 1;
  std::string out(indent, ' ');
  for (size_t i = 0; i < words.size(); ++i) {
    out += words[i];
    if (i == gaps) break;
    // Spread the remainder evenly across gaps rather than dumping
    // it all on the left: gap i gets its fair share of `extra`.
    size_t share = ((i + 1) * extra) / gaps - (i * extra) / gaps;
    out.append(1 + share, ' ');
  }
  return out;
}

// ------------------------------------------------- Offline dictionary
//
// A small built-in dictionary of common difficult / literary words,
// written for this firmware in plain language. The table is sorted
// by word so lookup is a binary search. It is a reading aid for
// words tapped on the page, not a replacement for a real
// dictionary: unknown words simply return nullptr.

namespace {

struct DictEntry {
  const char *word;
  const char *definition;
};

const DictEntry kDictionary[] = {
    {"abate", "To become less intense or widespread."},
    {"acute", "Sharp, intense, or keenly perceptive."},
    {"aesthetic", "Concerned with beauty and artistic taste."},
    {"ambiguous", "Open to more than one interpretation; unclear."},
    {"anguish", "Severe mental or physical suffering."},
    {"apathy", "A lack of interest, enthusiasm, or concern."},
    {"ardent", "Passionate and enthusiastic."},
    {"astute", "Shrewd, with a sharp ability to judge situations."},
    {"banal", "Dull because it has been used too often."},
    {"barren", "Unable to produce life or crops; empty."},
    {"beguile", "To charm someone, often in a deceptive way."},
    {"benevolent", "Kind and generous, wishing others well."},
    {"benign", "Gentle and harmless."},
    {"bleak", "Gloomy, offering little hope."},
    {"candid", "Frank and honest, saying what one thinks."},
    {"candor", "Openness and honesty in speech."},
    {"capricious", "Changing suddenly, on a whim."},
    {"coherent", "Logical and consistent, easy to follow."},
    {"complacent", "Smugly satisfied, unaware of possible danger."},
    {"concise", "Brief but complete."},
    {"contemplate", "To think deeply about or consider something."},
    {"contempt", "A feeling that someone or something is beneath respect."},
    {"daunt", "To intimidate, making someone lose confidence."},
    {"dearth", "A scarcity or lack of something."},
    {"defiant", "Openly resisting authority or opposition."},
    {"desolate", "Deserted, empty, and bleak."},
    {"diligent", "Careful and persistent in work."},
    {"disdain", "Scorn; a feeling that something is unworthy."},
    {"dormant", "Inactive, as if asleep, but able to wake."},
    {"earnest", "Serious and sincere."},
    {"eloquent", "Fluent and persuasive in speech or writing."},
    {"elusive", "Hard to catch, find, or remember."},
    {"enigma", "A puzzling person or thing."},
    {"ephemeral", "Lasting for a very short time."},
    {"erratic", "Irregular and unpredictable."},
    {"eternal", "Lasting forever, without end."},
    {"exquisite", "Extremely beautiful or delicate, finely made."},
    {"fallacy", "A mistaken belief or faulty reasoning."},
    {"fathom", "To understand deeply; also to measure depth."},
    {"fervent", "Passionate and intense."},
    {"fickle", "Changing loyalties or tastes often."},
    {"fleeting", "Lasting only briefly."},
    {"forlorn", "Pitifully sad, lonely, or abandoned."},
    {"fragile", "Easily broken or damaged."},
    {"futile", "Pointless, incapable of success."},
    {"gallant", "Brave and noble-minded."},
    {"genial", "Friendly and cheerful."},
    {"guile", "Sly cunning used to deceive."},
    {"haggard", "Looking exhausted and worn."},
    {"haughty", "Arrogantly superior."},
    {"havoc", "Widespread destruction or confusion."},
    {"hostile", "Unfriendly or opposed."},
    {"immense", "Extremely large."},
    {"impartial", "Fair, not favouring one side."},
    {"impetuous", "Acting quickly, without thinking first."},
    {"indignant", "Angry at unfair treatment."},
    {"inevitable", "Certain to happen; unavoidable."},
    {"ingenious", "Clever, original, and inventive."},
    {"intricate", "Very detailed and complicated."},
    {"jeopardy", "Danger of harm or loss."},
    {"jubilant", "Extremely joyful and triumphant."},
    {"keen", "Eager and enthusiastic; sharp and perceptive."},
    {"lament", "To express grief or sorrow; to mourn."},
    {"languid", "Slow and relaxed, lacking energy."},
    {"lavish", "Rich, luxurious, or generously given."},
    {"lethargy", "A lack of energy or enthusiasm; sluggishness."},
    {"linger", "To stay longer than necessary; to remain."},
    {"lucid", "Clear and easy to understand; thinking clearly."},
    {"majestic", "Grand, impressive, and dignified."},
    {"malice", "A desire to harm others."},
    {"meager", "Small in amount; inadequate."},
    {"melancholy", "A deep, pensive sadness."},
    {"meticulous", "Very careful about details."},
    {"mitigate", "To make something less severe or harmful."},
    {"mundane", "Ordinary and dull; of this world."},
    {"naive", "Innocent and inexperienced, trusting too easily."},
    {"negligent", "Failing to take proper care."},
    {"nimble", "Quick and light in movement; mentally quick."},
    {"nocturnal", "Active at night."},
    {"obscure", "Not well known; hard to understand."},
    {"obsolete", "No longer used; outdated."},
    {"obstinate", "Stubbornly refusing to change."},
    {"ominous", "Suggesting something bad will happen."},
    {"opaque", "Not transparent; hard to understand."},
    {"pensive", "Deep in thought, often sadly."},
    {"peril", "Serious danger."},
    {"perplex", "To confuse or puzzle."},
    {"persevere", "To keep going despite difficulty."},
    {"placid", "Calm and peaceful, not easily upset."},
    {"ponder", "To think carefully about something."},
    {"potent", "Powerful, with a strong effect."},
    {"precarious", "Dangerously uncertain or unstable."},
    {"profound", "Deep and intense; having great insight."},
    {"prudent", "Careful and sensible, avoiding risk."},
    {"quaint", "Attractively old-fashioned or unusual."},
    {"quell", "To suppress or put an end to; to calm."},
    {"quiver", "To tremble or shake slightly."},
    {"radiant", "Glowing brightly; clearly joyful."},
    {"rancor", "Bitter, long-lasting resentment."},
    {"rebuke", "To sharply criticise or reprimand."},
    {"reconcile", "To restore friendly relations; to make consistent."},
    {"relentless", "Never stopping or weakening."},
    {"reluctant", "Unwilling and hesitant."},
    {"resilient", "Able to recover quickly from difficulty."},
    {"reticent", "Reserved, not revealing one's thoughts."},
    {"reverence", "Deep respect and awe."},
    {"ruthless", "Cruel, without pity."},
    {"sagacious", "Wise, with good judgment."},
    {"sanction", "Official approval; also an official penalty."},
    {"scarce", "In short supply."},
    {"scorn", "Contempt and disdain."},
    {"serene", "Calm, peaceful, and untroubled."},
    {"shrewd", "Having sharp, clever judgment."},
    {"solemn", "Serious, dignified, and formal."},
    {"solitude", "The state of being alone."},
    {"somber", "Dark, gloomy, and serious."},
    {"sparse", "Thinly scattered; few."},
    {"stoic", "Enduring hardship without complaint or display."},
    {"subtle", "Delicate and not obvious; hard to notice."},
    {"tacit", "Understood without being said."},
    {"tangible", "Real and able to be touched; clearly measurable."},
    {"tedious", "Boring because long and repetitive."},
    {"tenacious", "Holding firmly; persistent."},
    {"terse", "Brief and abrupt in speech."},
    {"tranquil", "Calm and peaceful."},
    {"transient", "Lasting only a short time."},
    {"turbulent", "Chaotic and violently disturbed."},
    {"unanimous", "Fully agreed by everyone."},
    {"uncanny", "Strange and mysterious, seemingly supernatural."},
    {"undermine", "To gradually weaken."},
    {"unravel", "To undo something tangled; to solve a mystery."},
    {"vague", "Unclear and not specific."},
    {"valiant", "Brave and determined."},
    {"valor", "Great courage in danger or battle."},
    {"vehement", "Forceful, passionate, and intense."},
    {"vigilant", "Watchful for danger."},
    {"vigor", "Physical strength and energy."},
    {"vivid", "Bright and intense; producing clear images in the mind."},
    {"vulnerable", "Exposed to harm or attack."},
    {"wane", "To decrease gradually in size or power."},
    {"wary", "Cautious about possible danger."},
    {"weary", "Very tired; tired of something."},
    {"wistful", "Longing sadly for something past or out of reach."},
    {"wither", "To dry up and shrivel; to lose vitality."},
    {"yearn", "To long deeply for something."},
    {"yield", "To produce or give; to give way under pressure."},
    {"zeal", "Great energy and enthusiasm for a cause."},
    {"zest", "Enthusiastic enjoyment; the outer peel of citrus fruit."},
};

const char *lookupExact(const std::string &word) {
  const DictEntry *begin = kDictionary;
  const DictEntry *end =
      kDictionary + sizeof(kDictionary) / sizeof(kDictionary[0]);
  const DictEntry *it = std::lower_bound(
      begin, end, word,
      [](const DictEntry &entry, const std::string &value) {
        return value.compare(entry.word) > 0;
      });
  if (it != end && word == it->word) return it->definition;
  return nullptr;
}

bool endsWith(const std::string &s, const char *suffix) {
  size_t n = std::string(suffix).size();
  return s.size() > n && s.compare(s.size() - n, n, suffix) == 0;
}

}  // namespace

const char *lookupWord(const std::string &word) {
  std::string cleaned = cleanWord(word);
  if (cleaned.empty()) return nullptr;
  if (const char *def = lookupExact(cleaned)) return def;

  // Simple inflections, so a tapped "perplexed" / "vividly" /
  // "lingering" still finds its base word.
  std::vector<std::string> candidates;
  if (endsWith(cleaned, "'s")) {
    candidates.push_back(cleaned.substr(0, cleaned.size() - 2));
  }
  if (endsWith(cleaned, "ies")) {
    candidates.push_back(cleaned.substr(0, cleaned.size() - 3) + "y");
  }
  if (endsWith(cleaned, "es")) {
    candidates.push_back(cleaned.substr(0, cleaned.size() - 2));
  }
  if (endsWith(cleaned, "s")) {
    candidates.push_back(cleaned.substr(0, cleaned.size() - 1));
  }
  if (endsWith(cleaned, "ing")) {
    std::string stem = cleaned.substr(0, cleaned.size() - 3);
    candidates.push_back(stem);
    candidates.push_back(stem + "e");
  }
  if (endsWith(cleaned, "ed")) {
    candidates.push_back(cleaned.substr(0, cleaned.size() - 2));
    candidates.push_back(cleaned.substr(0, cleaned.size() - 1));
  }
  if (endsWith(cleaned, "ly")) {
    candidates.push_back(cleaned.substr(0, cleaned.size() - 2));
  }
  for (const std::string &candidate : candidates) {
    if (const char *def = lookupExact(candidate)) return def;
  }
  return nullptr;
}

}  // namespace readerfeat
}  // namespace eink
