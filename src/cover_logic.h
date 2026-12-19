#pragma once
//
// cover_logic.h — pure (host-testable) book-cover math.
//
// Cover format (shared by device, upload-page JS and tests):
//   180 x 270 pixels, raw 4bpp, row-major, high nibble = left
//   pixel, nibble = grey 0 (black) .. 15 (white). Exactly
//   180*270/2 = 24300 bytes. Same nibble order as the Ui
//   framebuffer and the sleep photo.
// No Arduino dependency so this compiles in a host test too.
//

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace eink {
namespace coverfeat {

static const int kCoverW = 180;
static const int kCoverH = 270;
static const size_t kCoverBytes = (size_t)kCoverW * kCoverH / 2;  // 24300

inline bool validCoverSize(size_t bytes) { return bytes == kCoverBytes; }

// Pack two grey levels (0..15) into one byte, left pixel high.
inline uint8_t packPair(uint8_t left, uint8_t right) {
  return (uint8_t)(((left & 0x0F) << 4) | (right & 0x0F));
}
inline uint8_t unpackLeft(uint8_t packed) { return (uint8_t)(packed >> 4); }
inline uint8_t unpackRight(uint8_t packed) { return (uint8_t)(packed & 0x0F); }

// Grey level 0..15 for one pixel of a packed cover buffer.
// Caller guarantees raw has kCoverBytes and x/y are in range.
inline uint8_t coverPixel(const uint8_t *raw, int x, int y) {
  size_t idx = (size_t)y * kCoverW + x;
  uint8_t packed = raw[idx / 2];
  return (idx & 1) ? unpackRight(packed) : unpackLeft(packed);
}
inline void setCoverPixel(uint8_t *raw, int x, int y, uint8_t grey) {
  size_t idx = (size_t)y * kCoverW + x;
  if (idx & 1) {
    raw[idx / 2] = packPair(unpackLeft(raw[idx / 2]), grey);
  } else {
    raw[idx / 2] = packPair(grey, unpackRight(raw[idx / 2]));
  }
}

// Luminance 0..255 -> grey 0..15 (0 black, 15 white), rounded.
// The upload-page JS uses the identical formula before dithering.
inline uint8_t greyFromLuminance(int lum255) {
  if (lum255 < 0) lum255 = 0;
  if (lum255 > 255) lum255 = 255;
  return (uint8_t)((lum255 * 15 + 127) / 255);
}
inline int luminanceFromRgb(int r, int g, int b) {
  // Rec. 601, integer math; JS mirror uses the same weights.
  return (299 * r + 587 * g + 114 * b + 500) / 1000;
}

// Nearest-neighbour source coordinate for destination index d
// (0..dstN-1) sampling a srcN-wide image. Used when drawing a
// 180x270 cover into a smaller/larger library cell.
inline int scaleCoord(int d, int dstN, int srcN) {
  if (dstN <= 0 || srcN <= 0) return 0;
  int s = (int)(((long)d * srcN) / dstN);
  if (s >= srcN) s = srcN - 1;
  return s;
}

// Centre-crop rectangle (in source pixels) with the cover's 2:3
// aspect. JS canvas conversion and on-device JPEG decode both
// crop this way so a chosen picture fills the cover, no bars.
struct CropRect { int x, y, w, h; };
inline CropRect centreCrop(int srcW, int srcH) {
  CropRect c{0, 0, srcW, srcH};
  if (srcW <= 0 || srcH <= 0) return c;
  // Compare srcW/srcH with kCoverW/kCoverH without floats.
  if ((long)srcW * kCoverH > (long)srcH * kCoverW) {
    c.w = (int)((long)srcH * kCoverW / kCoverH);
    c.x = (srcW - c.w) / 2;
  } else {
    c.h = (int)((long)srcW * kCoverH / kCoverW);
    c.y = (srcH - c.h) / 2;
  }
  if (c.w < 1) c.w = 1;
  if (c.h < 1) c.h = 1;
  return c;
}

// Filesystem-safe cover stem for a book filename: basename, drop
// the final extension, replace path/FAT-hostile chars with '-',
// no leading/trailing dots or spaces, capped at 72 chars.
// "My Book!.epub" -> "My Book!"; "../../etc/passwd" -> "passwd".
inline std::string coverStem(const std::string &filename) {
  std::string name = filename;
  size_t slash = name.find_last_of("/\\");
  if (slash != std::string::npos) name = name.substr(slash + 1);
  size_t dot = name.find_last_of('.');
  if (dot == 0) name = "";  // extension only, e.g. ".epub"
  else if (dot != std::string::npos) name = name.substr(0, dot);
  std::string clean;
  for (size_t i = 0; i < name.size(); i++) {
    unsigned char c = (unsigned char)name[i];
    if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
        c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
      clean += '-';
    } else {
      clean += (char)c;
    }
  }
  while (!clean.empty() && (clean[0] == '.' || clean[0] == ' '))
    clean.erase(0, 1);
  while (!clean.empty() &&
         (clean[clean.size() - 1] == '.' || clean[clean.size() - 1] == ' '))
    clean.erase(clean.size() - 1, 1);
  if (clean.empty()) clean = "book";
  if (clean.size() > 72) clean = clean.substr(0, 72);
  return clean;
}

}  // namespace coverfeat
}  // namespace eink
