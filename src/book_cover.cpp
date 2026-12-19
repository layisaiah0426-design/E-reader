// book_cover.cpp — see book_cover.h. Drawing goes through Ui::
// (greyImage into the 4bpp framebuffer); JPEG decode via
// TJpg_Decoder (Bodmer, FreeBSD-style licence) into a PSRAM
// grayscale buffer, then centre-crop + Floyd-Steinberg to the
// 180x270 4bpp cover format. PNG decodes via PNGdec (BitBank,
// Apache-2.0) into the same buffer; interlaced and 16-bit PNGs
// are not supported by that decoder and keep the placeholder.

#include "book_cover.h"

#include <FS.h>
#include <SD.h>
#include <PNGdec.h>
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

// Decoded grayscale cover (one byte per pixel, 0..255), filled
// by either the JPEG or PNG decoder below.
uint8_t *g_decGrey = nullptr;
int g_decW = 0;
int g_decH = 0;

bool jpgOutput(int16_t x, int16_t y, uint16_t w, uint16_t h,
               uint16_t *bitmap) {
  if (!g_decGrey) return false;
  for (int row = 0; row < h; row++) {
    int yy = y + row;
    if (yy < 0 || yy >= g_decH) continue;
    for (int col = 0; col < w; col++) {
      int xx = x + col;
      if (xx < 0 || xx >= g_decW) continue;
      uint16_t px = bitmap[row * w + col];
      int r = ((px >> 11) & 0x1F) * 255 / 31;
      int g = ((px >> 5) & 0x3F) * 255 / 63;
      int b = (px & 0x1F) * 255 / 31;
      g_decGrey[(size_t)yy * g_decW + xx] =
          (uint8_t)coverfeat::luminanceFromRgb(r, g, b);
    }
  }
  return true;
}

bool isJpeg(const uint8_t *data, size_t len) {
  return len > 3 && data[0] == 0xFF && data[1] == 0xD8;
}
bool isPng(const uint8_t *data, size_t len) {
  static const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  return len > 8 && memcmp(data, kSig, 8) == 0;
}

bool allocDecGrey(int w, int h) {
  size_t bytes = (size_t)w * h;
  g_decGrey = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (!g_decGrey) g_decGrey = (uint8_t *)malloc(bytes);
  if (!g_decGrey) return false;
  memset(g_decGrey, 0xFF, bytes);  // white where decode leaves gaps
  g_decW = w;
  g_decH = h;
  return true;
}
void freeDecGrey() {
  free(g_decGrey);
  g_decGrey = nullptr;
  g_decW = g_decH = 0;
}

// JPEG -> g_decGrey (TJpg scale keeps decoded size bounded).
bool decodeJpeg(const uint8_t *data, size_t len) {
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
  if (!allocDecGrey(decW, decH)) return false;
  TJpgDec.setJpgScale(scale);
  TJpgDec.setSwapBytes(false);
  TJpgDec.setCallback(jpgOutput);
  if (!TJpgDec.drawJpg(0, 0, data, (uint32_t)len)) {
    freeDecGrey();
    return false;
  }
  return true;
}

// PNG -> g_decGrey via PNGdec. The decoder object holds a 32KB
// inflate window, so it is allocated in PSRAM on first use
// (not static internal RAM, not on the stack).
PNG *g_pngPtr = nullptr;
PNG &pngDecoder() {
  if (!g_pngPtr) {
    g_pngPtr = (PNG *)heap_caps_malloc(sizeof(PNG), MALLOC_CAP_SPIRAM);
    if (!g_pngPtr) g_pngPtr = (PNG *)malloc(sizeof(PNG));
    if (g_pngPtr) memset(g_pngPtr, 0, sizeof(PNG));
  }
  return *g_pngPtr;
}
uint16_t *g_pngLine = nullptr;  // one RGB565 line, sized to width

int pngDraw(PNGDRAW *draw) {
  if (!g_decGrey || !g_pngLine || draw->y < 0 || draw->y >= g_decH)
    return 0;
  // Alpha composited over white (background 0x00FFFFFF, BGR
  // byte order per PNGdec); palette/grey/RGB all become RGB565.
  pngDecoder().getLineAsRGB565(draw, g_pngLine, PNG_RGB565_LITTLE_ENDIAN,
                        0x00FFFFFF);
  int w = draw->iWidth < g_decW ? draw->iWidth : g_decW;
  for (int x = 0; x < w; x++) {
    uint16_t px = g_pngLine[x];
    int r = ((px >> 11) & 0x1F) * 255 / 31;
    int g = ((px >> 5) & 0x3F) * 255 / 63;
    int b = (px & 0x1F) * 255 / 31;
    g_decGrey[(size_t)draw->y * g_decW + x] =
        (uint8_t)coverfeat::luminanceFromRgb(r, g, b);
  }
  return 1;
}

bool decodePng(const uint8_t *data, size_t len) {
  PNG &png = pngDecoder();
  if (!g_pngPtr) return false;
  // PNGdec takes a non-const buffer but does not modify it.
  if (png.openRAM((uint8_t *)data, (int)len, pngDraw) != PNG_SUCCESS)
    return false;
  int w = png.getWidth();
  int h = png.getHeight();
  // PNGdec limits: no Adam7 interlace, no 16-bit channels.
  bool ok = w >= 1 && h >= 1 && w <= kMaxDecodedW && h <= kMaxDecodedH &&
            !png.isInterlaced();
  if (ok) ok = allocDecGrey(w, h);
  if (ok) {
    g_pngLine = (uint16_t *)heap_caps_malloc((size_t)w * 2,
                                             MALLOC_CAP_SPIRAM);
    if (!g_pngLine) g_pngLine = (uint16_t *)malloc((size_t)w * 2);
    ok = g_pngLine != nullptr;
  }
  if (ok) ok = png.decode(nullptr, 0) == PNG_SUCCESS;
  free(g_pngLine);
  g_pngLine = nullptr;
  png.close();
  if (!ok) freeDecGrey();
  return ok;
}

}  // namespace

bool coverSaveFromImage(const String &bookFilename, const uint8_t *data,
                        size_t len) {
  if (!data || len == 0 || len > kMaxCoverImageBytes) return false;
  bool decoded = false;
  const char *kind = "";
  if (isJpeg(data, len)) {
    decoded = decodeJpeg(data, len);
    kind = "JPEG";
  } else if (isPng(data, len)) {
    decoded = decodePng(data, len);
    kind = "PNG";
  } else {
    Serial.println("[cover] embedded cover is not JPEG/PNG; placeholder kept");
    return false;
  }
  if (!decoded) {
    Serial.print("[cover] embedded ");
    Serial.print(kind);
    Serial.println(" cover failed to decode; placeholder kept");
    return false;
  }
  int decW = g_decW;
  int decH = g_decH;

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
    freeDecGrey();
    return false;
  }
  for (int y = 0; y < H; y++) {
    int sy = crop.y + coverfeat::scaleCoord(y, H, crop.h);
    for (int x = 0; x < W; x++) {
      int sx = crop.x + coverfeat::scaleCoord(x, W, crop.w);
      work[(size_t)y * W + x] = (float)g_decGrey[(size_t)sy * decW + sx];
    }
  }
  freeDecGrey();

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
    Serial.print("[cover] embedded ");
    Serial.print(kind);
    Serial.print(" cover cached for ");
    Serial.println(bookFilename);
  }
  return ok;
}

}  // namespace eink
