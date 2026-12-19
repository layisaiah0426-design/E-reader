// inflate.cpp — streaming raw-DEFLATE (RFC 1951) decompression.
// See inflate.h. Handles stored, fixed-Huffman and dynamic-Huffman
// blocks. Huffman decoding is the simple canonical bit-by-bit walk
// (puff-style): small and obviously correct; fast enough for book
// chapters on the ESP32-S3.

#include "inflate.h"

#include <stdlib.h>
#include <string.h>

namespace eink {
namespace {

const size_t kInBufSize = 4096;
const size_t kOutBufSize = 4096;
const uint32_t kWindowSize = 32768;
const int kMaxBits = 15;

const uint16_t kLengthBase[29] = {
    3,  4,  5,  6,  7,  8,  9,  10, 11, 13, 15, 17, 19, 23, 27,
    31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,
                                17,   25,   33,   49,   65,   97,   129,  193,
                                257,  385,  513,  769,  1025, 1537, 2049, 3073,
                                4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

struct Inflater {
  InflateSource source;
  InflateSink sink;
  uint32_t expectedSize = 0;
  uint32_t maxOutput = 0;

  uint8_t *inBuf = nullptr;
  size_t inPos = 0;
  size_t inLen = 0;
  bool sourceEof = false;

  uint32_t bitBuf = 0;
  int bitCnt = 0;

  uint8_t *window = nullptr;  // ring of the last kWindowSize output bytes
  uint8_t *outBuf = nullptr;
  size_t outLen = 0;
  uint32_t totalOut = 0;

  bool nextByte(uint8_t &b) {
    if (inPos >= inLen) {
      if (sourceEof) return false;
      size_t got = 0;
      if (!source.read(source.ctx, inBuf, kInBufSize, got)) return false;
      if (got == 0) {
        sourceEof = true;
        return false;
      }
      inPos = 0;
      inLen = got;
    }
    b = inBuf[inPos++];
    return true;
  }

  // Read n bits (0..16), LSB-first as DEFLATE packs them.
  bool bits(int n, uint32_t &value) {
    while (bitCnt < n) {
      uint8_t b;
      if (!nextByte(b)) return false;
      bitBuf |= (uint32_t)b << bitCnt;
      bitCnt += 8;
    }
    value = (n == 0) ? 0 : (bitBuf & ((1u << n) - 1u));
    bitBuf >>= n;
    bitCnt -= n;
    return true;
  }

  // Byte-aligned read for stored blocks: whole bytes already pulled
  // into bitBuf come first.
  bool alignedByte(uint8_t &b) {
    if (bitCnt >= 8) {
      b = (uint8_t)(bitBuf & 0xFF);
      bitBuf >>= 8;
      bitCnt -= 8;
      return true;
    }
    return nextByte(b);
  }

  bool flushOut() {
    if (outLen == 0) return true;
    bool ok = sink.write(sink.ctx, outBuf, outLen);
    outLen = 0;
    return ok;
  }

  bool emit(uint8_t b) {
    if (totalOut >= maxOutput) return false;
    window[totalOut % kWindowSize] = b;
    outBuf[outLen++] = b;
    totalOut++;
    if (outLen == kOutBufSize) return flushOut();
    return true;
  }
};

// Canonical Huffman table: counts per code length + symbols sorted by
// (length, symbol). Empty tables are allowed (a dynamic block may
// declare no distance codes); decode() then always fails.
struct Huffman {
  uint16_t counts[kMaxBits + 1] = {};
  uint16_t symbols[288] = {};
  int symbolCount = 0;

  // Build from per-symbol code lengths. Rejects oversubscribed codes
  // and incomplete codes, except the one-symbol code some encoders
  // emit (e.g. a single distance code).
  bool build(const uint8_t *lengths, int n) {
    memset(counts, 0, sizeof(counts));
    symbolCount = 0;
    for (int i = 0; i < n; i++) {
      if (lengths[i] > kMaxBits) return false;
      counts[lengths[i]]++;
      if (lengths[i] > 0) symbolCount++;
    }
    if (symbolCount == 0) return true;  // empty: decode() will fail
    // Oversubscribed / incomplete check (puff's left-over accounting).
    int left = 1;
    for (int len = 1; len <= kMaxBits; len++) {
      left <<= 1;
      left -= counts[len];
      if (left < 0) return false;  // oversubscribed
    }
    if (left > 0 && symbolCount != 1) return false;  // incomplete
    uint16_t offsets[kMaxBits + 1] = {};
    for (int len = 1; len < kMaxBits; len++) {
      offsets[len + 1] = offsets[len] + counts[len];
    }
    for (int sym = 0; sym < n; sym++) {
      if (lengths[sym] > 0) symbols[offsets[lengths[sym]]++] = (uint16_t)sym;
    }
    return true;
  }

  // Decode one symbol, or -1 on corrupt input / empty table.
  int decode(Inflater &inf) const {
    int code = 0;   // code value being accumulated
    int first = 0;  // first canonical code of this length
    int index = 0;  // index of first symbol of this length
    for (int len = 1; len <= kMaxBits; len++) {
      uint32_t bit;
      if (!inf.bits(1, bit)) return -1;
      code |= (int)bit;
      int count = counts[len];
      if (code - count < first) return symbols[index + (code - first)];
      index += count;
      first = (first + count) << 1;
      code <<= 1;
    }
    return -1;
  }
};

bool inflateStoredBlock(Inflater &inf) {
  // Skip bits to the next byte boundary, then LEN / NLEN / raw bytes.
  uint32_t drop;
  if (!inf.bits(inf.bitCnt % 8, drop)) return false;
  uint8_t lo, hi, nlo, nhi;
  if (!inf.alignedByte(lo) || !inf.alignedByte(hi) || !inf.alignedByte(nlo) ||
      !inf.alignedByte(nhi)) {
    return false;
  }
  uint32_t len = lo | ((uint32_t)hi << 8);
  uint32_t nlen = nlo | ((uint32_t)nhi << 8);
  if (len != (~nlen & 0xFFFF)) return false;
  for (uint32_t i = 0; i < len; i++) {
    uint8_t b;
    if (!inf.alignedByte(b)) return false;
    if (!inf.emit(b)) return false;
  }
  return true;
}

bool inflateCompressedBlock(Inflater &inf, const Huffman &lit,
                            const Huffman &dist) {
  while (true) {
    int sym = lit.decode(inf);
    if (sym < 0) return false;
    if (sym < 256) {
      if (!inf.emit((uint8_t)sym)) return false;
    } else if (sym == 256) {
      return true;  // end of block
    } else {
      int li = sym - 257;
      if (li >= 29) return false;
      uint32_t extra;
      if (!inf.bits(kLengthExtra[li], extra)) return false;
      uint32_t length = kLengthBase[li] + extra;
      int dsym = dist.decode(inf);
      if (dsym < 0 || dsym >= 30) return false;
      if (!inf.bits(kDistExtra[dsym], extra)) return false;
      uint32_t distance = kDistBase[dsym] + extra;
      if (distance > inf.totalOut || distance > kWindowSize) return false;
      // Copy from the window; overlapping copies repeat, per RFC 1951.
      for (uint32_t i = 0; i < length; i++) {
        uint8_t b = inf.window[(inf.totalOut - distance) % kWindowSize];
        if (!inf.emit(b)) return false;
      }
    }
  }
}

bool inflateFixedBlock(Inflater &inf) {
  uint8_t litLengths[288];
  for (int i = 0; i < 288; i++) {
    litLengths[i] = (i < 144) ? 8 : (i < 256) ? 9 : (i < 280) ? 7 : 8;
  }
  uint8_t distLengths[32];
  for (int i = 0; i < 32; i++) distLengths[i] = 5;
  Huffman lit, dist;
  if (!lit.build(litLengths, 288) || !dist.build(distLengths, 32)) return false;
  return inflateCompressedBlock(inf, lit, dist);
}

bool inflateDynamicBlock(Inflater &inf) {
  uint32_t v;
  if (!inf.bits(5, v)) return false;
  int hlit = (int)v + 257;
  if (!inf.bits(5, v)) return false;
  int hdist = (int)v + 1;
  if (!inf.bits(4, v)) return false;
  int hclen = (int)v + 4;
  if (hlit > 288 || hdist > 32) return false;

  static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                                     11, 4, 12, 3, 13, 2, 14, 1, 15};
  uint8_t codeLengths[19] = {};
  for (int i = 0; i < hclen; i++) {
    if (!inf.bits(3, v)) return false;
    codeLengths[kOrder[i]] = (uint8_t)v;
  }
  Huffman codeHuff;
  if (!codeHuff.build(codeLengths, 19)) return false;
  if (codeHuff.symbolCount == 0) return false;

  uint8_t lengths[288 + 32] = {};
  int total = hlit + hdist;
  int i = 0;
  while (i < total) {
    int sym = codeHuff.decode(inf);
    if (sym < 0) return false;
    if (sym < 16) {
      lengths[i++] = (uint8_t)sym;
    } else if (sym == 16) {
      if (i == 0) return false;  // repeat with nothing before it
      if (!inf.bits(2, v)) return false;
      int repeat = 3 + (int)v;
      if (i + repeat > total) return false;
      uint8_t prev = lengths[i - 1];
      while (repeat-- > 0) lengths[i++] = prev;
    } else if (sym == 17) {
      if (!inf.bits(3, v)) return false;
      int repeat = 3 + (int)v;
      if (i + repeat > total) return false;
      i += repeat;  // lengths[] already zero
    } else {  // sym == 18
      if (!inf.bits(7, v)) return false;
      int repeat = 11 + (int)v;
      if (i + repeat > total) return false;
      i += repeat;
    }
  }
  if (lengths[256] == 0) return false;  // end-of-block code required
  Huffman lit, dist;
  if (!lit.build(lengths, hlit)) return false;
  if (!dist.build(lengths + hlit, hdist)) return false;
  return inflateCompressedBlock(inf, lit, dist);
}

}  // namespace

bool inflateRaw(const InflateSource &source, const InflateSink &sink,
                uint32_t expectedSize, uint32_t maxOutput) {
  Inflater inf;
  inf.source = source;
  inf.sink = sink;
  inf.expectedSize = expectedSize;
  inf.maxOutput = maxOutput;
  inf.inBuf = (uint8_t *)malloc(kInBufSize);
  inf.outBuf = (uint8_t *)malloc(kOutBufSize);
  inf.window = (uint8_t *)malloc(kWindowSize);
  bool ok = inf.inBuf && inf.outBuf && inf.window;
  if (ok && expectedSize > maxOutput) ok = false;

  while (ok) {
    uint32_t header;
    if (!inf.bits(3, header)) {
      ok = false;
      break;
    }
    bool finalBlock = (header & 1) != 0;
    uint32_t type = (header >> 1) & 3;
    if (type == 0) {
      ok = inflateStoredBlock(inf);
    } else if (type == 1) {
      ok = inflateFixedBlock(inf);
    } else if (type == 2) {
      ok = inflateDynamicBlock(inf);
    } else {
      ok = false;  // reserved block type
    }
    if (ok && finalBlock) break;
  }
  if (ok) ok = inf.flushOut();
  if (ok && expectedSize != 0 && inf.totalOut != expectedSize) ok = false;

  free(inf.inBuf);
  free(inf.outBuf);
  free(inf.window);
  return ok;
}

}  // namespace eink
