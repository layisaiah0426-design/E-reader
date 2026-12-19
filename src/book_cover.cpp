// book_cover.cpp — see book_cover.h. Drawing goes through Ui::
// (greyImage into the 4bpp framebuffer); JPEG decode via
// TJpg_Decoder (Bodmer, FreeBSD-style licence) into a PSRAM
// grayscale buffer, then centre-crop + Floyd-Steinberg to the
// 180x270 4bpp cover format. PNG is not decoded on-device.

#include "book_cover.h"

#include <FS.h>
#include <SD.h>
#include <TJpg_Decoder.h>
#include <esp_heap_caps.h>
#include <string.h>
#include <vector>

#include "config.h"
#include "cover_logic.h"
#include "store.h"
#include "ui.h"

namespace eink {
namespace {

const char *kCoversDir = "/books/.covers";
const char *kCoverTmpPath = "/books/.covers/.cover.tmp";
// Embedded cover caps: source bytes and decoded pixels. A cover
// bigger than this keeps the placeholder (choose a picture).
const size_t kMaxCoverImageBytes = 3u * 1024 * 1024;
const int kMaxDecodedW = 1440;
const int kMaxDecodedH = 2160;

String stemOf(const String &bookFilename) {
  return String(
      coverfeat::coverStem(std::string(bookFilename.c_str())).c_str());
}

bool ensureCoversDir() {
  if (!Store::sdAvailable()) return false;
  SD.mkdir(BOOKS_DIR);
  SD.mkdir(kCoversDir);
  return true;
}

}  // namespace

String coverPathForBook(const String &bookFilename) {
  return String(kCoversDir) + "/" + stemOf(bookFilename) + ".raw";
}
String coverNonePathForBook(const String &bookFilename) {
  return String(kCoversDir) + "/" + stemOf(bookFilename) + ".none";
}

bool coverExists(const String &bookFilename) {
  if (!Store::sdAvailable()) return false;
  File f = SD.open(coverPathForBook(bookFilename), FILE_READ);
  if (!f) return false;
  bool ok = coverfeat::validCoverSize((size_t)f.size());
  f.close();
  return ok;
}

bool coverMarkedNone(const String &bookFilename) {
  return Store::sdAvailable() && SD.exists(coverNonePathForBook(bookFilename));
}

void coverMarkNone(const String &bookFilename) {
  if (!ensureCoversDir()) return;
  File f = SD.open(coverNonePathForBook(bookFilename), FILE_WRITE);
  if (f) f.close();
}

bool coverSaveRaw(const String &bookFilename, const uint8_t *data,
                  size_t len) {
  if (!data || !coverfeat::validCoverSize(len)) return false;
  if (!ensureCoversDir()) return false;
  SD.remove(kCoverTmpPath);
  File f = SD.open(kCoverTmpPath, FILE_WRITE);
  if (!f) return false;
  size_t written = f.write(data, len);
  f.close();
  if (written != len) {
    SD.remove(kCoverTmpPath);
    return false;
  }
  String path = coverPathForBook(bookFilename);
  SD.remove(path);
  if (!SD.rename(kCoverTmpPath, path)) {
    SD.remove(kCoverTmpPath);
    return false;
  }
  SD.remove(coverNonePathForBook(bookFilename));
  return true;
}

bool coverRemove(const String &bookFilename) {
  if (!Store::sdAvailable()) return false;
  SD.remove(coverPathForBook(bookFilename));
  coverMarkNone(bookFilename);
  return true;
}

void coverDeleteFiles(const String &bookFilename) {
  if (!Store::sdAvailable()) return;
  SD.remove(coverPathForBook(bookFilename));
  SD.remove(coverNonePathForBook(bookFilename));
}

bool coverDraw(int16_t x, int16_t y, int16_t w, int16_t h,
               const String &bookFilename) {
  if (!Store::sdAvailable() || w <= 0 || h <= 0) return false;
  File f = SD.open(coverPathForBook(bookFilename), FILE_READ);
  if (!f) return false;
  if (!coverfeat::validCoverSize((size_t)f.size())) {
    f.close();
    return false;
  }
  uint8_t *raw = (uint8_t *)heap_caps_malloc(coverfeat::kCoverBytes,
                                             MALLOC_CAP_SPIRAM);
  if (!raw) raw = (uint8_t *)malloc(coverfeat::kCoverBytes);
  if (!raw) {
    f.close();
    return false;
  }
  size_t got = f.read(raw, coverfeat::kCoverBytes);
  f.close();
  if (got != coverfeat::kCoverBytes) {
    free(raw);
    return false;
  }
  Ui::greyImage(x, y, w, h, raw, coverfeat::kCoverW, coverfeat::kCoverH);
  free(raw);
  Ui::rect(x, y, w, h, false);
  return true;
}

namespace {

// TJpg_Decoder output sink: decoded RGB565 blocks -> grayscale
// buffer (decodedW x decodedH, one byte per pixel, 0..255).
uint8_t *g_jpgGrey = nullptr;
int g_jpgW = 0;
int g_jpgH = 0;

bool jpgOutput(int16_t x, int16_t y, uint16_t w, uint16_t h,
               uint16_t *bitmap) {
  if (!g_jpgGrey) return false;
  for (int row = 0; row < h; row++) {
    int yy = y + row;
    if (yy < 0 || yy >= g_jpgH) continue;
    for (int col = 0; col < w; col++) {
      int xx = x + col;
      if (xx < 0 || xx >= g_jpgW) continue;
      uint16_t px = bitmap[row * w + col];
      int r = ((px >> 11) & 0x1F) * 255 / 31;
      int g = ((px >> 5) & 0x3F) * 255 / 63;
      int b = (px & 0x1F) * 255 / 31;
      g_jpgGrey[(size_t)yy * g_jpgW + xx] =
          (uint8_t)coverfeat::luminanceFromRgb(r, g, b);
    }
  }
  return true;
}

bool isJpeg(const uint8_t *data, size_t len) {
  return len > 3 && data[0] == 0xFF && data[1] == 0xD8;
}

}  // namespace

bool coverSaveFromImage(const String &bookFilename, const uint8_t *data,
                        size_t len) {
  if (!data || len == 0 || len > kMaxCoverImageBytes) return false;
  if (!isJpeg(data, len)) {
    // PNG/GIF/WebP embedded covers are not decoded on-device.
    Serial.println("[cover] embedded cover is not JPEG; placeholder kept");
    return false;
  }
  uint16_t srcW = 0, srcH = 0;
  if (!TJpgDec.getJpgSize(&srcW, &srcH, data, (uint32_t)len) ||
      srcW == 0 || srcH == 0) {
    return false;
  }
  // Pick the TJpg scale (1/2/4/8) that keeps the decoded image
  // at/above cover size where possible, within the pixel caps.
  uint8_t scale = 1;
  while (scale < 8 &&
         ((int)srcW / (scale * 2) >= coverfeat::kCoverW) &&
         ((int)srcH / (scale * 2) >= coverfeat::kCoverH)) {
    scale = (uint8_t)(scale * 2);
  }
  while (scale < 8 && ((int)srcW / scale > kMaxDecodedW ||
                       (int)srcH / scale > kMaxDecodedH)) {
    scale = (uint8_t)(scale * 2);
  }
  int decW = (int)srcW / scale;
  int decH = (int)srcH / scale;
  if (decW < 1 || decH < 1 || decW > kMaxDecodedW || decH > kMaxDecodedH)
    return false;

  size_t greyBytes = (size_t)decW * decH;
  g_jpgGrey = (uint8_t *)heap_caps_malloc(greyBytes, MALLOC_CAP_SPIRAM);
  if (!g_jpgGrey) g_jpgGrey = (uint8_t *)malloc(greyBytes);
  if (!g_jpgGrey) return false;
  memset(g_jpgGrey, 0xFF, greyBytes);
  g_jpgW = decW;
  g_jpgH = decH;

  TJpgDec.setJpgScale(scale);
  TJpgDec.setSwapBytes(false);
  TJpgDec.setCallback(jpgOutput);
  bool decoded = TJpgDec.drawJpg(0, 0, data, (uint32_t)len);
  if (!decoded) {
    free(g_jpgGrey);
    g_jpgGrey = nullptr;
    return false;
  }

  // Centre-crop to 2:3, resample to 180x270, Floyd-Steinberg
  // dither to 16 grey levels (float error buffer, PSRAM).
  coverfeat::CropRect crop = coverfeat::centreCrop(decW, decH);
  const int W = coverfeat::kCoverW;
  const int H = coverfeat::kCoverH;
  float *work = (float *)heap_caps_malloc((size_t)W * H * sizeof(float),
                                          MALLOC_CAP_SPIRAM);
  if (!work) work = (float *)malloc((size_t)W * H * sizeof(float));
  uint8_t *raw = (uint8_t *)malloc(coverfeat::kCoverBytes);
  if (!work || !raw) {
    free(work);
    free(raw);
    free(g_jpgGrey);
    g_jpgGrey = nullptr;
    return false;
  }
  for (int y = 0; y < H; y++) {
    int sy = crop.y + coverfeat::scaleCoord(y, H, crop.h);
    for (int x = 0; x < W; x++) {
      int sx = crop.x + coverfeat::scaleCoord(x, W, crop.w);
      work[(size_t)y * W + x] = (float)g_jpgGrey[(size_t)sy * decW + sx];
    }
  }
  free(g_jpgGrey);
  g_jpgGrey = nullptr;

  memset(raw, 0, coverfeat::kCoverBytes);
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x++) {
      float old = work[(size_t)y * W + x];
      uint8_t grey = coverfeat::greyFromLuminance((int)(old + 0.5f));
      coverfeat::setCoverPixel(raw, x, y, grey);
      float err = old - (float)grey * 255.0f / 15.0f;
      if (x + 1 < W) work[(size_t)y * W + x + 1] += err * 7.0f / 16.0f;
      if (y + 1 < H) {
        if (x > 0) work[(size_t)(y + 1) * W + x - 1] += err * 3.0f / 16.0f;
        work[(size_t)(y + 1) * W + x] += err * 5.0f / 16.0f;
        if (x + 1 < W)
          work[(size_t)(y + 1) * W + x + 1] += err * 1.0f / 16.0f;
      }
    }
  }
  free(work);
  bool ok = coverSaveRaw(bookFilename, raw, coverfeat::kCoverBytes);
  free(raw);
  if (ok) {
    Serial.print("[cover] embedded JPEG cover cached for ");
    Serial.println(bookFilename);
  }
  return ok;
}

}  // namespace eink
