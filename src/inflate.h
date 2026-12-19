#pragma once
//
// inflate.h — streaming raw-DEFLATE (RFC 1951) decompression, for
// DEFLATED (method 8) ZIP entries in EPUBs (see reader.cpp).
//
// No Arduino dependency: input and output go through callbacks, so
// this compiles and is testable on a host machine too. Memory use is
// bounded regardless of entry size: a 4 KB input buffer, a 4 KB
// output buffer, and the 32 KB DEFLATE back-reference window, all
// heap-allocated for the duration of one call (~40 KB total). The
// caller decides where output lands (Reader appends it to the book
// text String in 4 KB chunks).
//

#include <stddef.h>
#include <stdint.h>

namespace eink {

// read(): fill buf with up to len bytes, set got to the count.
// Return false only on a hard read error; got==0 means end of input.
struct InflateSource {
  bool (*read)(void *ctx, uint8_t *buf, size_t len, size_t &got);
  void *ctx;
};

// write(): consume len decompressed bytes. Return false to abort.
struct InflateSink {
  bool (*write)(void *ctx, const uint8_t *buf, size_t len);
  void *ctx;
};

// Decompress one raw DEFLATE stream (no zlib/gzip wrapper — exactly
// what a ZIP method-8 entry holds). Stops at the stream's final
// block; trailing bytes in the source are not consumed as output.
// Fails (returns false) on corrupt input, on output exceeding
// maxOutput bytes (zip-bomb guard), or when expectedSize is non-zero
// and the decompressed size does not match it exactly.
bool inflateRaw(const InflateSource &source, const InflateSink &sink,
                uint32_t expectedSize, uint32_t maxOutput);

}  // namespace eink
