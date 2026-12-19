//
// ui.cpp — display abstraction implementation.
//
// Real framebuffer rendering (2026-12-19 bring-up): every primitive
// draws into a portrait 540x960 4bpp framebuffer in PSRAM
// (nibble = grey level, 0 = black, 15 = white); Ui::refresh() hands
// it to Hw::pushFrame(), which rotates it into the ED047TC1's
// native 960x540 frame and refreshes via epdiy when built with
// EINK_USE_EPDIY=1 (esp32-s3-lite env). Text uses the vendored
// classic 5x7 font (src/font5x7.c, Adafruit GFX, BSD) scaled by
// size, matching the layout metrics the screens were built with
// (charWidth = 6*size, line height 8*size+4).
//

#include "ui.h"
#include "hw.h"

#include <esp_heap_caps.h>
#include <string.h>

extern "C" const unsigned char eink_font5x7[];

namespace eink {
namespace Ui {
namespace {

uint8_t *g_fb = nullptr;  // 540*960/2 = 259200 bytes
const uint8_t GREY_BLACK = 0;
const uint8_t GREY_WHITE = 15;
bool g_inverted = false;  // Reader dark theme (white-on-black)
uint8_t fgGrey() { return g_inverted ? GREY_WHITE : GREY_BLACK; }

bool ensureFb() {
  if (g_fb) return true;
  size_t bytes = (size_t)W * H / 2;
  g_fb = (uint8_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
  if (!g_fb) g_fb = (uint8_t *)malloc(bytes);
  if (g_fb) memset(g_fb, 0xFF, bytes);
  return g_fb != nullptr;
}

void setPixel(int16_t x, int16_t y, uint8_t grey) {
  if (x < 0 || x >= (int16_t)W || y < 0 || y >= (int16_t)H) return;
  if (!ensureFb()) return;
  uint32_t idx = (uint32_t)y * W + x;
  if (idx & 1) {
    g_fb[idx / 2] = (g_fb[idx / 2] & 0xF0) | (grey & 0x0F);
  } else {
    g_fb[idx / 2] = (g_fb[idx / 2] & 0x0F) | ((grey & 0x0F) << 4);
  }
}

void fillRectGrey(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t grey) {
  for (int16_t yy = y; yy < y + h; yy++) {
    for (int16_t xx = x; xx < x + w; xx++) setPixel(xx, yy, grey);
  }
}

void drawText(int16_t x, int16_t y, const String &s, uint8_t size, bool bold,
              uint8_t grey) {
  if (size == 0) size = 1;
  int16_t cx = x;
  for (size_t i = 0; i < s.length(); i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '\n') {
      cx = x;
      y += 8 * size + 4;
      continue;
    }
    const unsigned char *glyph = &eink_font5x7[(size_t)c * 5];
    for (int col = 0; col < 5; col++) {
      uint8_t bits = glyph[col];
      for (int row = 0; row < 7; row++) {
        if (!(bits & (1 << row))) continue;
        fillRectGrey(cx + col * size, y + row * size, size, size, grey);
        if (bold) {
          fillRectGrey(cx + col * size + 1, y + row * size, size, size, grey);
        }
      }
    }
    cx += 6 * size;
  }
}

void drawLineGrey(int16_t x1, int16_t y1, int16_t x2, int16_t y2,
                  uint8_t grey) {
  int16_t dx = abs(x2 - x1), sx = x1 < x2 ? 1 : -1;
  int16_t dy = -abs(y2 - y1), sy = y1 < y2 ? 1 : -1;
  int16_t err = dx + dy;
  for (;;) {
    setPixel(x1, y1, grey);
    if (x1 == x2 && y1 == y2) break;
    int16_t e2 = 2 * err;
    if (e2 >= dy) { err += dy; x1 += sx; }
    if (e2 <= dx) { err += dx; y1 += sy; }
  }
}

}  // namespace

void begin() { ensureFb(); }

uint8_t *framebuffer() { return ensureFb() ? g_fb : nullptr; }

int16_t charWidth(uint8_t size) {
  return 6 * (size == 0 ? 1 : size);
}

int wrapLines(const String &s, int16_t w, uint8_t size, String *outLines, int maxLines) {
  int16_t cw = charWidth(size);
  int maxChars = w / cw;
  if (maxChars < 1) maxChars = 1;
  int count = 0;
  int start = 0;
  int len = s.length();
  while (start < len && count < maxLines) {
    int end = start + maxChars;
    if (end >= len) {
      outLines[count++] = s.substring(start);
      break;
    }
    int br = s.lastIndexOf(' ', end);
    if (br <= start) br = end;
    outLines[count++] = s.substring(start, br);
    start = br + 1;
    while (start < len && s[start] == ' ') start++;
  }
  return count;
}

void clear() {
  if (ensureFb()) memset(g_fb, 0xFF, (size_t)W * H / 2);
}

void refresh(bool full) {
  if (!ensureFb()) return;
  Hw::pushFrame(g_fb, full);
}

void setInverted(bool inverted) { g_inverted = inverted; }
bool inverted() { return g_inverted; }

void greyRect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t level) {
  if (level > 15) level = 15;
  fillRectGrey(x, y, w, h, level);
}

void text(int16_t x, int16_t y, const String &s, uint8_t size, bool bold) {
  drawText(x, y, s, size, bold, fgGrey());
}

void greyImage(int16_t x, int16_t y, int16_t w, int16_t h,
               const uint8_t *raw4bpp, int16_t srcW, int16_t srcH) {
  if (!raw4bpp || w <= 0 || h <= 0 || srcW <= 0 || srcH <= 0) return;
  for (int16_t yy = 0; yy < h; yy++) {
    int32_t sy = (int32_t)yy * srcH / h;
    for (int16_t xx = 0; xx < w; xx++) {
      int32_t sx = (int32_t)xx * srcW / w;
      uint32_t idx = (uint32_t)sy * srcW + sx;
      uint8_t packed = raw4bpp[idx / 2];
      uint8_t grey = (idx & 1) ? (packed & 0x0F) : (packed >> 4);
      setPixel(x + xx, y + yy, grey);
    }
  }
}

void textSpaced(int16_t x, int16_t y, const String &s, uint8_t size,
                int16_t letterExtraPx, int16_t wordExtraPx, bool bold) {
  if (size == 0) size = 1;
  int16_t cx = x;
  uint8_t grey = fgGrey();
  for (size_t i = 0; i < s.length(); i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '\n') {
      cx = x;
      y += 8 * size + 4;
      continue;
    }
    const unsigned char *glyph = &eink_font5x7[(size_t)c * 5];
    for (int col = 0; col < 5; col++) {
      uint8_t bits = glyph[col];
      for (int row = 0; row < 7; row++) {
        if (!(bits & (1 << row))) continue;
        fillRectGrey(cx + col * size, y + row * size, size, size, grey);
        if (bold)
          fillRectGrey(cx + col * size + 1, y + row * size, size, size, grey);
      }
    }
    cx += 6 * size + letterExtraPx + (c == ' ' ? wordExtraPx : 0);
  }
}

void textWhite(int16_t x, int16_t y, const String &s, uint8_t size, bool bold) {
  drawText(x, y, s, size, bold, GREY_WHITE);
}

void textCentered(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size, bool bold) {
  int16_t tw = s.length() * charWidth(size);
  int16_t tx = x + (w - tw) / 2;
  if (tx < x) tx = x;
  text(tx, y, s, size, bold);
}

int textWrapped(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size, uint8_t lineH) {
  if (lineH == 0) lineH = 8 * size + 4;
  String lines[12];
  int n = wrapLines(s, w, size, lines, 12);
  for (int i = 0; i < n; i++) text(x, y + i * lineH, lines[i], size);
  return n;
}

void rect(int16_t x, int16_t y, int16_t w, int16_t h, bool filled) {
  if (filled) {
    fillRectGrey(x, y, w, h, fgGrey());
    return;
  }
  hline(x, y, w);
  hline(x, y + h - 1, w);
  line(x, y, x, y + h - 1);
  line(x + w - 1, y, x + w - 1, y + h - 1);
}

void filledRect(int16_t x, int16_t y, int16_t w, int16_t h, bool black) {
  fillRectGrey(x, y, w, h, (black != g_inverted) ? GREY_BLACK : GREY_WHITE);
}

void line(int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
  drawLineGrey(x1, y1, x2, y2, fgGrey());
}

void hline(int16_t x, int16_t y, int16_t w) { line(x, y, x + w - 1, y); }

void circle(int16_t x, int16_t y, int16_t r, bool filled) {
  for (int16_t yy = y - r; yy <= y + r; yy++) {
    for (int16_t xx = x - r; xx <= x + r; xx++) {
      int32_t d2 = (int32_t)(xx - x) * (xx - x) + (int32_t)(yy - y) * (yy - y);
      if (filled ? (d2 <= (int32_t)r * r)
                 : (d2 <= (int32_t)r * r && d2 >= (int32_t)(r - 1) * (r - 1))) {
        setPixel(xx, yy, fgGrey());
      }
    }
  }
}

void progressBar(int16_t x, int16_t y, int16_t w, int16_t h, float frac) {
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  rect(x, y, w, h, false);
  if (w > 2 && h > 2) {
    fillRectGrey(x + 1, y + 1, (int16_t)((w - 2) * frac), h - 2, fgGrey());
  }
}

void statusBar(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  text(12, 8, timeStr, 2, true);
  String right = String(batteryPct) + "%" + (wifiConnected ? " WiFi" : " offline");
  text(W - 12 - (int16_t)right.length() * charWidth(2), 8, right, 2);
  hline(0, STATUS_BAR_H - 1, W);
}

void tile(int16_t x, int16_t y, int16_t w, int16_t h, const String &title, const String &subtitle) {
  rect(x, y, w, h, false);
  textCentered(x, y + h / 2 - 14, w, title, 2, true);
  if (subtitle.length() > 0) textCentered(x, y + h / 2 + 12, w, subtitle, 1);
}

void button(int16_t x, int16_t y, int16_t w, int16_t h, const String &label, bool selected) {
  rect(x, y, w, h, selected);
  int16_t tw = label.length() * charWidth(2);
  int16_t tx = x + (w - tw) / 2;
  if (tx < x) tx = x;
  if (selected && !g_inverted) {
    textWhite(tx, y + h / 2 - 8, label, 2, true);
  } else if (selected) {
    drawText(tx, y + h / 2 - 8, label, 2, true, GREY_BLACK);
  } else {
    text(tx, y + h / 2 - 8, label, 2, false);
  }
}

void checkbox(int16_t x, int16_t y, const String &label, bool checked) {
  rect(x, y, 24, 24, checked);
  if (checked) {
    drawLineGrey(x + 4, y + 12, x + 10, y + 19, GREY_WHITE);
    drawLineGrey(x + 10, y + 19, x + 21, y + 5, GREY_WHITE);
  }
  text(x + 34, y + 4, label, 2);
}

void header(const String &title) {
  text(12, CONTENT_Y + 8, title, 3, true);
  hline(12, CONTENT_Y + 44, W - 24);
}

void footerHint(const String &hint) {
  text(12, H - NAV_BAR_H - 22, hint, 1);
}

void toast(const String &msg) {
  textCentered(0, H / 2 - 10, W, msg, 2, true);
}

void flashBlack(uint32_t ms) {
  fillRectGrey(0, 0, W, H, GREY_BLACK);
  refresh(true);
  delay(ms);
  clear();
}

void drawTestPattern() {
  clear();
  rect(0, 0, W, H, false);
  textCentered(0, 16, W, "TOP", 3, true);
  textCentered(0, H - 48, W, "BOTTOM", 3, true);
  text(12, H / 2, "LEFT", 2, true);
  text(W - 12 - 5 * charWidth(2), H / 2, "RIGHT", 2, true);
  textCentered(0, 90, W, "E-ink test pattern", 2, true);
  textCentered(0, 120, W, "540x960 portrait", 2);
  // Grey ramp: 16 bars.
  for (int i = 0; i < 16; i++) {
    fillRectGrey(20 + i * 31, 180, 28, 80, (uint8_t)i);
  }
  textCentered(0, 275, W, "grey 0 (black) to 15 (white)", 1);
  circle(W / 2, 420, 90, false);
  circle(W / 2, 420, 40, true);
  textCentered(0, 545, W, "Tap corners + Home circle;", 2);
  textCentered(0, 575, W, "raw touch coords print on Serial.", 2);
  textCentered(0, 630, W, "If TOP is at the bottom,", 2);
  textCentered(0, 660, W, "flip EINK_ROTATION in config.h.", 2);
  refresh(true);
}

}  // namespace Ui
}  // namespace eink
