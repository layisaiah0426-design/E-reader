// pdf_text.cpp — best-effort PDF text extraction. See pdf_text.h
// for scope and honest limits.
//
// Approach (no xref parsing — robust to broken xref tables):
//   1. Check the %PDF- header; scan the file in chunks for
//      /Encrypt (encrypted -> refuse, never decrypt).
//   2. Scan for "stream" keywords. For each, inspect the object
//      dictionary just before it (rolling tail buffer): skip image
//      / object / xref / metadata / font-file streams, note
//      /Length and /Filter.
//   3. Get the stream bytes: raw, or FlateDecode via inflateRaw
//      (PDF FlateDecode is zlib-wrapped: skip the 2-byte zlib
//      header, raw DEFLATE after it; the Adler-32 trailer is never
//      consumed because inflateRaw stops at the final block).
//      ASCIIHexDecode / ASCII85Decode alone are also decoded.
//      One stream is buffered at a time, capped (zip-bomb guard).
//   4. Tokenise the content stream and extract Tj / TJ / ' / "
//      text, with Td/TD/T*/Tm/ET line breaks. Literal strings
//      (escapes, octal, nested parens) and hex strings (incl.
//      UTF-16BE) are decoded; bytes map WinAnsi/Latin-1 -> UTF-8.

#include "pdf_text.h"

#include <cstring>
#include <string>
#include <vector>

#include "inflate.h"

namespace eink {
namespace {

// ------------------------------------------------------------------ caps
const uint32_t kScanChunk = 4096;
const uint32_t kDictTailBytes = 4096;      // dict look-back before "stream"
const uint32_t kMaxStreamBytes = 4u * 1024 * 1024;   // per content stream
const uint32_t kMaxTotalStreamBytes = 64u * 1024 * 1024;  // all streams
const size_t kMinTextChars = 20;  // below this: NO_TEXT (scan / image PDF)

// ------------------------------------------------------------------ reading
bool readExact(const PdfReader &r, uint32_t offset, uint8_t *buf, size_t len) {
  size_t done = 0;
  while (done < len) {
    size_t got = 0;
    if (!r.readAt(r.ctx, offset + (uint32_t)done, buf + done, len - done, got))
      return false;
    if (got == 0) return false;  // EOF before len bytes
    done += got;
  }
  return true;
}

// Read up to len bytes; returns bytes actually read (0 on error/EOF).
size_t readUpTo(const PdfReader &r, uint32_t offset, uint8_t *buf, size_t len) {
  size_t done = 0;
  while (done < len) {
    size_t got = 0;
    if (!r.readAt(r.ctx, offset + (uint32_t)done, buf + done, len - done, got))
      break;
    if (got == 0) break;
    done += got;
  }
  return done;
}

bool containsBytes(const std::string &hay, const char *needle) {
  return hay.find(needle) != std::string::npos;
}

// Whole-file chunked search for a short ASCII needle (overlap-safe).
bool fileContains(const PdfReader &r, const char *needle) {
  size_t nlen = strlen(needle);
  std::string tail;
  uint8_t buf[kScanChunk];
  uint32_t offset = 0;
  while (offset < r.size) {
    size_t want = kScanChunk;
    if (offset + want > r.size) want = r.size - offset;
    size_t got = readUpTo(r, offset, buf, want);
    if (got == 0) break;
    std::string chunk = tail + std::string((const char *)buf, got);
    if (chunk.find(needle) != std::string::npos) return true;
    tail = chunk.size() > nlen ? chunk.substr(chunk.size() - nlen) : chunk;
    offset += (uint32_t)got;
  }
  return false;
}

// ------------------------------------------------------- dict inspection
// Parse a direct integer /Length from the dictionary tail. Returns
// -1 when absent or indirect ("/Length 12 0 R" — caller then scans
// for endstream instead).
int64_t dictLength(const std::string &dict) {
  size_t pos = dict.rfind("/Length");
  if (pos == std::string::npos) return -1;
  size_t i = pos + 7;
  // "/Length1" (font files) is not stream length.
  if (i < dict.size() && dict[i] >= '0' && dict[i] <= '9') return -1;
  while (i < dict.size() && (dict[i] == ' ' || dict[i] == '\t' ||
                             dict[i] == '\r' || dict[i] == '\n'))
    i++;
  if (i >= dict.size() || dict[i] < '0' || dict[i] > '9') return -1;
  int64_t value = 0;
  while (i < dict.size() && dict[i] >= '0' && dict[i] <= '9') {
    value = value * 10 + (dict[i] - '0');
    if (value > (int64_t)512 * 1024 * 1024) return -1;
    i++;
  }
  // Indirect reference "N G R" follows: the number we read is an
  // object number, not a length.
  size_t j = i;
  while (j < dict.size() && (dict[j] == ' ' || dict[j] == '\t')) j++;
  if (j < dict.size() && dict[j] >= '0' && dict[j] <= '9') {
    while (j < dict.size() && dict[j] >= '0' && dict[j] <= '9') j++;
    while (j < dict.size() && (dict[j] == ' ' || dict[j] == '\t')) j++;
    if (j < dict.size() && dict[j] == 'R') return -1;
  }
  return value;
}

enum class StreamFilter { NONE, FLATE, ASCII_HEX, ASCII85, UNSUPPORTED };

StreamFilter dictFilter(const std::string &dict) {
  size_t pos = dict.rfind("/Filter");
  if (pos == std::string::npos) return StreamFilter::NONE;
  // Look at the value right after /Filter (name or [array of names]).
  std::string rest = dict.substr(pos + 7, 80);
  bool flate = containsBytes(rest, "/FlateDecode") || containsBytes(rest, "/Fl");
  bool hex = containsBytes(rest, "/ASCIIHexDecode") || containsBytes(rest, "/AHx");
  bool a85 = containsBytes(rest, "/ASCII85Decode") || containsBytes(rest, "/A85");
  int kinds = (flate ? 1 : 0) + (hex ? 1 : 0) + (a85 ? 1 : 0);
  if (kinds == 0) return StreamFilter::UNSUPPORTED;  // LZW, DCT, JBIG2, ...
  if (kinds > 1) return StreamFilter::UNSUPPORTED;   // chained: skip honestly
  if (flate) return StreamFilter::FLATE;
  if (hex) return StreamFilter::ASCII_HEX;
  return StreamFilter::ASCII85;
}

// Streams that never hold page text.
bool dictIsNonContent(const std::string &dict) {
  return containsBytes(dict, "/ObjStm") || containsBytes(dict, "/XRef") ||
         containsBytes(dict, "/Image") || containsBytes(dict, "/Metadata") ||
         containsBytes(dict, "/FontFile") || containsBytes(dict, "/ToUnicode") ||
         containsBytes(dict, "/Pattern") || containsBytes(dict, "/Shading");
}

// ------------------------------------------------------------ stream bytes
struct FileSlice {
  const PdfReader *reader;
  uint32_t offset;
  uint32_t remaining;
};

bool sliceRead(void *ctx, uint8_t *buf, size_t len, size_t &got) {
  FileSlice *s = (FileSlice *)ctx;
  if (s->remaining == 0) {
    got = 0;
    return true;
  }
  size_t want = len < s->remaining ? len : s->remaining;
  got = readUpTo(*s->reader, s->offset, buf, want);
  s->offset += (uint32_t)got;
  s->remaining -= (uint32_t)got;
  return true;  // got==0 signals end of input to the inflater
}

struct StringSink {
  std::string *out;
  uint32_t cap;
};

bool stringWrite(void *ctx, const uint8_t *buf, size_t len) {
  StringSink *s = (StringSink *)ctx;
  if (s->out->size() + len > s->cap) return false;
  s->out->append((const char *)buf, len);
  return true;
}

// Read streamLen raw bytes at dataOffset into out (capped).
bool readRawStream(const PdfReader &r, uint32_t dataOffset, uint32_t streamLen,
                   std::string &out) {
  if (streamLen > kMaxStreamBytes) return false;
  out.clear();
  out.reserve(streamLen);
  uint8_t buf[kScanChunk];
  uint32_t done = 0;
  while (done < streamLen) {
    size_t want = kScanChunk;
    if (done + want > streamLen) want = streamLen - done;
    size_t got = readUpTo(r, dataOffset + done, buf, want);
    if (got == 0) return false;
    out.append((const char *)buf, got);
    done += (uint32_t)got;
  }
  return true;
}

bool decodeAsciiHex(const std::string &in, std::string &out) {
  out.clear();
  int hi = -1;
  for (char c : in) {
    if (c == '>') break;
    int v;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    else continue;  // whitespace etc.
    if (hi < 0) {
      hi = v;
    } else {
      out += (char)((hi << 4) | v);
      hi = -1;
      if (out.size() > kMaxStreamBytes) return false;
    }
  }
  if (hi >= 0) out += (char)(hi << 4);
  return true;
}

bool decodeAscii85(const std::string &in, std::string &out) {
  out.clear();
  uint32_t group = 0;
  int count = 0;
  for (size_t i = 0; i < in.size(); i++) {
    char c = in[i];
    if (c == '~') break;  // ~> terminator
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
        c == '\0')
      continue;
    if (c == 'z' && count == 0) {
      out.append(4, '\0');
      continue;
    }
    if (c < '!' || c > 'u') continue;
    group = group * 85 + (uint32_t)(c - '!');
    if (++count == 5) {
      out += (char)(group >> 24);
      out += (char)(group >> 16);
      out += (char)(group >> 8);
      out += (char)group;
      group = 0;
      count = 0;
      if (out.size() > kMaxStreamBytes) return false;
    }
  }
  if (count > 1) {
    for (int i = count; i < 5; i++) group = group * 85 + 84;
    for (int i = 0; i < count - 1; i++)
      out += (char)(group >> (24 - 8 * i));
  }
  return true;
}

// Inflate a FlateDecode stream. PDF wraps raw DEFLATE in zlib:
// 2-byte header (+ Adler-32 trailer, never consumed). Some broken
// generators emit raw DEFLATE — detect by the zlib header check
// and fall back to raw.
bool inflatePdfStream(const PdfReader &r, uint32_t dataOffset,
                      uint32_t streamLen, std::string &out) {
  if (streamLen < 2) return false;
  uint8_t head[2];
  if (!readExact(r, dataOffset, head, 2)) return false;
  bool zlib = (head[0] & 0x0F) == 8 &&
              (((unsigned)head[0] << 8) + head[1]) % 31 == 0;
  uint32_t skip = zlib ? 2 : 0;
  if (streamLen <= skip) return false;
  FileSlice slice{&r, dataOffset + skip, streamLen - skip};
  InflateSource source{sliceRead, &slice};
  out.clear();
  StringSink sink{&out, kMaxStreamBytes};
  InflateSink isink{stringWrite, &sink};
  // expectedSize 0 = unknown (PDF dicts rarely give decoded size).
  return inflateRaw(source, isink, 0, kMaxStreamBytes);
}

// ------------------------------------------------------- text accumulation
struct TextOut {
  const PdfTextSink *sink;
  uint32_t cap = 0;
  uint32_t written = 0;
  size_t nonSpace = 0;
  bool truncated = false;
  bool failed = false;
  char last = '\n';  // start-of-text behaves like a fresh line
  int nlRun = 1;      // consecutive newlines at the tail

  void raw(const char *data, size_t len) {
    if (failed || len == 0) return;
    if (written + len > cap) {
      size_t room = cap > written ? cap - written : 0;
      if (room > 0 && sink->write(sink->ctx, data, room)) written += room;
      truncated = true;
      return;
    }
    if (!sink->write(sink->ctx, data, len)) {
      failed = true;
      return;
    }
    written += (uint32_t)len;
  }

  void utf8(uint32_t cp) {
    char buf[4];
    size_t n = 0;
    if (cp < 0x80) {
      buf[n++] = (char)cp;
    } else if (cp < 0x800) {
      buf[n++] = (char)(0xC0 | (cp >> 6));
      buf[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      buf[n++] = (char)(0xE0 | (cp >> 12));
      buf[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
      buf[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
      buf[n++] = (char)(0xF0 | (cp >> 18));
      buf[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
      buf[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
      buf[n++] = (char)(0x80 | (cp & 0x3F));
    }
    raw(buf, n);
    last = buf[n - 1];
  }

  // One decoded character (already a Unicode code point).
  void ch(uint32_t cp) {
    if (cp == '\r') cp = '\n';
    if (cp == '\t') cp = ' ';
    if (cp < 0x20 && cp != '\n') return;  // drop other controls
    if (cp == ' ' && (last == ' ' || last == '\n')) return;
    if (cp == '\n' && last == '\n') {
      // Allow one blank line (paragraph gap), no more: track via
      // a second sentinel in `last` is overkill — callers use
      // newline()/blankLine() for structure; bare \n in strings
      // collapses to a single line break.
      return;
    }
    utf8(cp);
    nlRun = cp == '\n' ? nlRun + 1 : 0;
    if (cp != ' ' && cp != '\n') nonSpace++;
  }

  void space() { ch(' '); }

  void newline() {
    if (last == '\n' || written == 0) return;
    utf8('\n');
    nlRun = 1;
  }

  void blankLine() {
    if (written == 0 || nlRun >= 2) return;
    while (nlRun < 2) {
      utf8('\n');
      nlRun++;
    }
  }
};

// WinAnsi 0x80-0x9F printable mappings (rest -> drop / space).
uint32_t winAnsiHigh(uint8_t b) {
  switch (b) {
    case 0x80: return 0x20AC;  // €
    case 0x82: return 0x201A;
    case 0x83: return 0x0192;
    case 0x84: return 0x201E;
    case 0x85: return 0x2026;  // …
    case 0x86: return 0x2020;
    case 0x87: return 0x2021;
    case 0x88: return 0x02C6;
    case 0x89: return 0x2030;
    case 0x8A: return 0x0160;
    case 0x8B: return 0x2039;
    case 0x8C: return 0x0152;
    case 0x8E: return 0x017D;
    case 0x91: return 0x2018;  // ‘
    case 0x92: return 0x2019;  // ’
    case 0x93: return 0x201C;  // “
    case 0x94: return 0x201D;  // ”
    case 0x95: return 0x2022;  // •
    case 0x96: return 0x2013;  // –
    case 0x97: return 0x2014;  // —
    case 0x98: return 0x02DC;
    case 0x99: return 0x2122;  // ™
    case 0x9A: return 0x0161;
    case 0x9B: return 0x203A;
    case 0x9C: return 0x0153;
    case 0x9E: return 0x017E;
    case 0x9F: return 0x0178;
    default: return 0;  // undefined in WinAnsi: drop
  }
}

// Emit a decoded PDF string (raw bytes) as text. Handles UTF-16BE
// (BOM, or the tell-tale 00 xx pattern) and WinAnsi/Latin-1 bytes.
void emitPdfString(TextOut &out, const std::string &s) {
  size_t i = 0;
  bool utf16 = false;
  if (s.size() >= 2 && (uint8_t)s[0] == 0xFE && (uint8_t)s[1] == 0xFF) {
    utf16 = true;
    i = 2;
  } else if (s.size() >= 4 && s.size() % 2 == 0) {
    // Heuristic: most high bytes zero -> UTF-16BE without BOM.
    size_t zeros = 0, pairs = s.size() / 2;
    for (size_t k = 0; k < pairs; k++)
      if (s[2 * k] == '\0') zeros++;
    if (pairs >= 2 && zeros * 4 >= pairs * 3) utf16 = true;
  }
  if (utf16) {
    for (; i + 1 < s.size(); i += 2) {
      uint32_t cp = ((uint8_t)s[i] << 8) | (uint8_t)s[i + 1];
      if (cp >= 0xD800 && cp <= 0xDBFF && i + 3 < s.size()) {
        uint32_t lo = ((uint8_t)s[i + 2] << 8) | (uint8_t)s[i + 3];
        if (lo >= 0xDC00 && lo <= 0xDFFF) {
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          i += 2;
        }
      }
      if (cp == 0xFEFF) continue;
      out.ch(cp);
    }
    return;
  }
  for (; i < s.size(); i++) {
    uint8_t b = (uint8_t)s[i];
    if (b < 0x80) {
      out.ch(b);
    } else if (b < 0xA0) {
      uint32_t cp = winAnsiHigh(b);
      if (cp) out.ch(cp);
    } else {
      out.ch(b);  // Latin-1 == Unicode code point
    }
  }
}

// -------------------------------------------------- content-stream parsing
struct Operand {
  enum Kind { NONE, STRING, ARRAY, NUMBER, NAME } kind = NONE;
  std::string str;                       // STRING bytes
  std::vector<Operand> items;            // ARRAY items
  double number = 0;                     // NUMBER
};

bool isPdfSpace(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' ||
         c == '\0';
}
bool isDelimiter(char c) {
  return isPdfSpace(c) || c == '(' || c == ')' || c == '<' || c == '>' ||
         c == '[' || c == ']' || c == '{' || c == '}' || c == '/' ||
         c == '%';
}

// Parse a literal string starting at s[pos]=='('.
std::string parseLiteralString(const std::string &s, size_t &pos) {
  std::string out;
  pos++;  // '('
  int depth = 1;
  while (pos < s.size() && depth > 0) {
    char c = s[pos++];
    if (c == '\\') {
      if (pos >= s.size()) break;
      char e = s[pos++];
      switch (e) {
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case '(': out += '('; break;
        case ')': out += ')'; break;
        case '\\': out += '\\'; break;
        case '\r':
          if (pos < s.size() && s[pos] == '\n') pos++;
          break;  // line continuation
        case '\n':
          break;  // line continuation
        default:
          if (e >= '0' && e <= '7') {
            int value = e - '0';
            for (int k = 0; k < 2 && pos < s.size() && s[pos] >= '0' &&
                            s[pos] <= '7';
                 k++) {
              value = value * 8 + (s[pos++] - '0');
            }
            out += (char)(value & 0xFF);
          } else {
            out += e;
          }
          break;
      }
    } else if (c == '(') {
      depth++;
      out += c;
    } else if (c == ')') {
      if (--depth > 0) out += c;
    } else {
      out += c;
    }
  }
  return out;
}

// Parse a hex string starting at s[pos]=='<' (single, not '<<').
std::string parseHexString(const std::string &s, size_t &pos) {
  std::string out;
  pos++;  // '<'
  int hi = -1;
  while (pos < s.size() && s[pos] != '>') {
    char c = s[pos++];
    int v;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    else continue;
    if (hi < 0) hi = v;
    else {
      out += (char)((hi << 4) | v);
      hi = -1;
    }
  }
  if (pos < s.size()) pos++;  // '>'
  if (hi >= 0) out += (char)(hi << 4);
  return out;
}

void emitArrayText(TextOut &out, const Operand &array) {
  for (const Operand &item : array.items) {
    if (item.kind == Operand::STRING) {
      emitPdfString(out, item.str);
    } else if (item.kind == Operand::NUMBER) {
      // TJ kerning numbers are in thousandths of an em; a large
      // negative number moves the next glyph right = a word gap.
      if (item.number < -120) out.space();
    }
  }
}

void parseContentStream(const std::string &s, TextOut &out) {
  // Only bother with streams that actually show text.
  if (s.find("Tj") == std::string::npos &&
      s.find("TJ") == std::string::npos)
    return;

  std::vector<Operand> stack;
  size_t pos = 0;
  while (pos < s.size() && !out.failed && !out.truncated) {
    char c = s[pos];
    if (isPdfSpace(c)) {
      pos++;
      continue;
    }
    if (c == '%') {  // comment to end of line
      while (pos < s.size() && s[pos] != '\n' && s[pos] != '\r') pos++;
      continue;
    }
    if (c == '(') {
      Operand op;
      op.kind = Operand::STRING;
      op.str = parseLiteralString(s, pos);
      stack.push_back(std::move(op));
      continue;
    }
    if (c == '<') {
      if (pos + 1 < s.size() && s[pos + 1] == '<') {
        // Inline dict (marked content etc.): skip to '>>' roughly.
        size_t end = s.find(">>", pos + 2);
        pos = end == std::string::npos ? s.size() : end + 2;
        stack.clear();
        continue;
      }
      Operand op;
      op.kind = Operand::STRING;
      op.str = parseHexString(s, pos);
      stack.push_back(std::move(op));
      continue;
    }
    if (c == '[') {
      pos++;
      Operand array;
      array.kind = Operand::ARRAY;
      while (pos < s.size()) {
        char a = s[pos];
        if (isPdfSpace(a)) {
          pos++;
        } else if (a == ']') {
          pos++;
          break;
        } else if (a == '(') {
          Operand item;
          item.kind = Operand::STRING;
          item.str = parseLiteralString(s, pos);
          array.items.push_back(std::move(item));
        } else if (a == '<' && !(pos + 1 < s.size() && s[pos + 1] == '<')) {
          Operand item;
          item.kind = Operand::STRING;
          item.str = parseHexString(s, pos);
          array.items.push_back(std::move(item));
        } else if (a == '/') {
          while (pos < s.size() && !isDelimiter(s[pos])) pos++;
        } else {
          // Number (TJ kerning) or stray token.
          size_t start = pos;
          while (pos < s.size() && !isDelimiter(s[pos])) pos++;
          if (pos == start) pos++;  // stray delimiter, don't spin
          std::string tok = s.substr(start, pos - start);
          char *endp = nullptr;
          double v = strtod(tok.c_str(), &endp);
          if (endp != tok.c_str()) {
            Operand item;
            item.kind = Operand::NUMBER;
            item.number = v;
            array.items.push_back(std::move(item));
          }
        }
      }
      stack.push_back(std::move(array));
      continue;
    }
    if (c == '/') {  // name operand
      pos++;
      while (pos < s.size() && !isDelimiter(s[pos])) pos++;
      Operand op;
      op.kind = Operand::NAME;
      stack.push_back(std::move(op));
      continue;
    }

    // Bare token: number or operator.
    size_t start = pos;
    if (c == '\'' || c == '"') {
      pos++;  // single-char operators
    } else {
      while (pos < s.size() && !isDelimiter(s[pos])) pos++;
      if (pos == start) {  // stray delimiter like '>' or ']'
        pos++;
        continue;
      }
    }
    std::string tok = s.substr(start, pos - start);
    char *endp = nullptr;
    double v = strtod(tok.c_str(), &endp);
    if (endp != tok.c_str() && *endp == '\0') {
      Operand op;
      op.kind = Operand::NUMBER;
      op.number = v;
      stack.push_back(std::move(op));
      continue;
    }

    // Operator: act, then clear operands (PDF operators consume
    // their operands; keeping the stack bounded also guards
    // against malformed streams).
    const Operand *lastStr = nullptr;
    const Operand *lastArray = nullptr;
    std::vector<double> numbers;
    for (const Operand &op : stack) {
      if (op.kind == Operand::STRING) lastStr = &op;
      else if (op.kind == Operand::ARRAY) lastArray = &op;
      else if (op.kind == Operand::NUMBER) numbers.push_back(op.number);
    }
    if (tok == "Tj") {
      if (lastStr) emitPdfString(out, lastStr->str);
    } else if (tok == "TJ") {
      if (lastArray) emitArrayText(out, *lastArray);
    } else if (tok == "'" || tok == "\"") {
      out.newline();
      if (lastStr) emitPdfString(out, lastStr->str);
    } else if (tok == "Td" || tok == "TD") {
      // tx ty: vertical move = new line; big horizontal move on
      // the same line (column / tab) = word gap.
      if (numbers.size() >= 2) {
        if (numbers[numbers.size() - 1] != 0) out.newline();
        else if (numbers[numbers.size() - 2] > 20 ||
                 numbers[numbers.size() - 2] < -20)
          out.space();
      }
    } else if (tok == "T*" || tok == "Tm") {
      out.newline();
    } else if (tok == "ET") {
      out.blankLine();
    }
    stack.clear();
    if (stack.capacity() > 64) stack.shrink_to_fit();
  }
}

}  // namespace

PdfResult pdfExtractText(const PdfReader &reader, const PdfTextSink &sink,
                         uint32_t maxTextBytes, uint32_t *outTextBytes) {
  if (outTextBytes) *outTextBytes = 0;
  if (reader.size < 8) return PdfResult::NOT_PDF;

  // Header: %PDF- within the first kilobyte (spec allows leading junk).
  {
    uint8_t head[1024];
    size_t got = readUpTo(reader, 0, head,
                          reader.size < sizeof(head) ? reader.size
                                                     : sizeof(head));
    std::string headStr((const char *)head, got);
    if (headStr.find("%PDF-") == std::string::npos) return PdfResult::NOT_PDF;
  }

  // Encrypted? Refuse clearly; never attempt decryption.
  if (fileContains(reader, "/Encrypt")) return PdfResult::ENCRYPTED;

  TextOut out;
  out.sink = &sink;
  out.cap = maxTextBytes;

  uint32_t totalStreamBytes = 0;
  bool sawAnyStream = false;

  // Scan for stream...endstream, keeping a rolling dict tail.
  std::string tail;  // last bytes before current scan position
  uint32_t offset = 0;
  uint8_t buf[kScanChunk];
  while (offset < reader.size && !out.failed && !out.truncated) {
    size_t want = kScanChunk;
    if (offset + want > reader.size) want = reader.size - offset;
    size_t got = readUpTo(reader, offset, buf, want);
    if (got == 0) break;
    std::string chunk = tail + std::string((const char *)buf, got);
    uint32_t chunkBase = offset - (uint32_t)tail.size();

    size_t searchFrom = tail.size() > 16 ? tail.size() - 16 : 0;
    bool consumedStream = false;
    while (true) {
      size_t kw = chunk.find("stream", searchFrom);
      if (kw == std::string::npos) break;
      // Not "endstream", and followed by CRLF or LF (PDF spec).
      bool isEnd = kw >= 3 && chunk.compare(kw - 3, 3, "end") == 0;
      size_t after = kw + 6;
      size_t dataStart = std::string::npos;
      if (after + 1 < chunk.size() && chunk[after] == '\r' &&
          chunk[after + 1] == '\n')
        dataStart = after + 2;
      else if (after < chunk.size() && chunk[after] == '\n')
        dataStart = after + 1;
      if (isEnd || dataStart == std::string::npos) {
        searchFrom = kw + 6;
        continue;
      }
      // Word boundary before: "stream" starts a keyword, so the
      // previous char is a delimiter (usually '>' of the dict).
      if (kw > 0 && !isDelimiter(chunk[kw - 1]) && chunk[kw - 1] != '>') {
        searchFrom = kw + 6;
        continue;
      }

      uint32_t dataOffset = chunkBase + (uint32_t)dataStart;
      std::string dict = chunk.substr(
          kw > kDictTailBytes ? kw - kDictTailBytes : 0,
          kw > kDictTailBytes ? kDictTailBytes : kw);
      int64_t length = dictLength(dict);
      uint32_t streamLen;
      uint32_t nextOffset;  // where scanning resumes after this stream
      if (length >= 0 && dataOffset + (uint64_t)length <= reader.size) {
        streamLen = (uint32_t)length;
        nextOffset = dataOffset + streamLen;
      } else {
        // Unknown length: find endstream by scanning the file.
        uint32_t found = reader.size;
        std::string scanTail;
        uint32_t scanOff = dataOffset;
        while (scanOff < reader.size) {
          size_t swant = kScanChunk;
          if (scanOff + swant > reader.size) swant = reader.size - scanOff;
          size_t sgot = readUpTo(reader, scanOff, buf, swant);
          if (sgot == 0) break;
          std::string schunk =
              scanTail + std::string((const char *)buf, sgot);
          size_t epos = schunk.find("endstream");
          if (epos != std::string::npos) {
            found = scanOff - (uint32_t)scanTail.size() + (uint32_t)epos;
            break;
          }
          scanTail = schunk.size() > 16
                         ? schunk.substr(schunk.size() - 16)
                         : schunk;
          scanOff += (uint32_t)sgot;
        }
        streamLen = found > dataOffset ? found - dataOffset : 0;
        // Trailing EOL before endstream is not stream data.
        while (streamLen > 0) {
          uint8_t lastByte = 0;
          if (!readExact(reader, dataOffset + streamLen - 1, &lastByte, 1))
            break;
          if (lastByte == '\n' || lastByte == '\r') streamLen--;
          else break;
        }
        nextOffset = found < reader.size ? found + 9 : reader.size;
      }

      sawAnyStream = true;
      totalStreamBytes += streamLen;
      if (totalStreamBytes <= kMaxTotalStreamBytes &&
          !dictIsNonContent(dict)) {
        std::string content;
        bool ok = false;
        switch (dictFilter(dict)) {
          case StreamFilter::NONE:
            ok = readRawStream(reader, dataOffset, streamLen, content);
            break;
          case StreamFilter::FLATE:
            ok = inflatePdfStream(reader, dataOffset, streamLen, content);
            break;
          case StreamFilter::ASCII_HEX: {
            std::string raw;
            ok = readRawStream(reader, dataOffset, streamLen, raw) &&
                 decodeAsciiHex(raw, content);
            break;
          }
          case StreamFilter::ASCII85: {
            std::string raw;
            ok = readRawStream(reader, dataOffset, streamLen, raw) &&
                 decodeAscii85(raw, content);
            break;
          }
          case StreamFilter::UNSUPPORTED:
            ok = false;  // LZW/DCT/etc: skip, keep going
            break;
        }
        if (ok && !content.empty()) parseContentStream(content, out);
      }

      // Resume scanning after this stream's data (never inside it,
      // so binary data can't fake a nested "stream" keyword).
      offset = nextOffset;
      tail.clear();
      consumedStream = true;
      break;
    }
    if (consumedStream) continue;

    tail = chunk.size() > kDictTailBytes
               ? chunk.substr(chunk.size() - kDictTailBytes)
               : chunk;
    offset += (uint32_t)got;
  }

  if (out.truncated) {
    const char note[] = "\n\n[Extracted text truncated at the size limit.]\n";
    // Written past the cap on purpose so the reader sees why it ends.
    sink.write(sink.ctx, note, sizeof(note) - 1);
  }
  if (outTextBytes) *outTextBytes = out.written;
  if (out.failed) return PdfResult::ERROR;
  if (out.nonSpace < kMinTextChars)
    return sawAnyStream ? PdfResult::NO_TEXT : PdfResult::ERROR;
  return PdfResult::OK;
}

}  // namespace eink
