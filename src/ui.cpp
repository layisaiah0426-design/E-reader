//
// ui.cpp — display abstraction implementation.
//
// CURRENT STATE: Serial logging stubs. The GxEPD2 display object is
// intentionally not wired here — the Lite pinmap must be confirmed on
// first bring-up (see README.md). When it is confirmed, replace each
// Serial.println body with the matching display.* call; the app
// screens that call Ui:: do not change. Layout math (wrap, widths)
// in this file is real and shared by all screens.
//

#include "ui.h"

namespace eink {
namespace Ui {

int16_t charWidth(uint8_t size) {
  // Rough monospace-ish estimate: 6px per size unit at size 1.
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
    // Break at the last space before the limit.
    int br = s.lastIndexOf(' ', end);
    if (br <= start) br = end;  // long word: hard break
    outLines[count++] = s.substring(start, br);
    start = br + 1;
    while (start < len && s[start] == ' ') start++;
  }
  return count;
}

void clear() {
  Serial.println("[ui] clear");
}

void refresh(bool full) {
  Serial.print("[ui] refresh ");
  Serial.println(full ? "(full)" : "(partial)");
}

void text(int16_t x, int16_t y, const String &s, uint8_t size, bool bold) {
  Serial.print("[ui] text(");
  Serial.print(x); Serial.print(","); Serial.print(y);
  Serial.print(",\""); Serial.print(s);
  Serial.print("\",size="); Serial.print(size);
  Serial.print(bold ? ",bold)" : ")");
  Serial.println();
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
  Serial.print("[ui] rect(");
  Serial.print(x); Serial.print(","); Serial.print(y);
  Serial.print(","); Serial.print(w); Serial.print("x"); Serial.print(h);
  Serial.println(filled ? ",filled)" : ")");
}

void filledRect(int16_t x, int16_t y, int16_t w, int16_t h, bool black) {
  // Real display: fillRect(x, y, w, h, black ? GxEPD_BLACK : GxEPD_WHITE).
  Serial.print("[ui] filledRect(");
  Serial.print(x); Serial.print(","); Serial.print(y);
  Serial.print(","); Serial.print(w); Serial.print("x"); Serial.print(h);
  Serial.println(black ? ",black)" : ",white)");
}

void line(int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
  Serial.print("[ui] line(");
  Serial.print(x1); Serial.print(","); Serial.print(y1);
  Serial.print(" -> "); Serial.print(x2); Serial.print(","); Serial.print(y2);
  Serial.println(")");
}

void hline(int16_t x, int16_t y, int16_t w) { line(x, y, x + w, y); }

void circle(int16_t x, int16_t y, int16_t r, bool filled) {
  Serial.print("[ui] circle(");
  Serial.print(x); Serial.print(","); Serial.print(y);
  Serial.print(",r="); Serial.print(r);
  Serial.println(filled ? ",filled)" : ")");
}

void progressBar(int16_t x, int16_t y, int16_t w, int16_t h, float frac) {
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  rect(x, y, w, h, false);
  rect(x, y, (int16_t)(w * frac), h, true);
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
  textCentered(x, y + h / 2 - 8, w, label, 2, selected);
}

void checkbox(int16_t x, int16_t y, const String &label, bool checked) {
  rect(x, y, 24, 24, checked);
  if (checked) {
    line(x + 4, y + 12, x + 10, y + 19);
    line(x + 10, y + 19, x + 21, y + 5);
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
  // Timer Done signal: full black flash, then back. On real hardware
  // this is a full-refresh black frame held for ms, then redraw.
  Serial.print("[ui] flash black for ");
  Serial.print(ms);
  Serial.println(" ms");
  rect(0, 0, W, H, true);
  refresh(true);
  delay(ms);
  clear();
}

}  // namespace Ui
}  // namespace eink
