#pragma once
//
// ui.h — display abstraction for all app screens.
//
// Why this exists: the GxEPD2 display object is intentionally NOT wired
// up yet — the Lite pinmap must be confirmed on first bring-up (see the
// commented-out constructor in e-ink-display.ino and README.md). Every
// app screen in this firmware draws through Ui:: so that no screen
// invents its own display wiring. When the pinmap is confirmed, the
// bodies in ui.cpp are swapped from Serial logging to real
// display.* calls; no app screen needs to change.
//
// Coordinates are in the 540x960 portrait panel. (0,0) is top-left.
// Sizes: 1 = small, 2 = medium (default), 3 = large.
// Colours are black/white/grey only — the panel has 16 grey levels.
//

#include <Arduino.h>

namespace eink {
namespace Ui {

static const uint16_t W = 540;
static const uint16_t H = 960;

// Screen regions (locked layout)
static const uint16_t STATUS_BAR_H = 36;   // iPhone-style status bar
static const uint16_t NAV_BAR_H    = 44;   // bottom Back / Home / Refresh bar
static const uint16_t CONTENT_Y    = STATUS_BAR_H;
static const uint16_t CONTENT_H    = H - STATUS_BAR_H - NAV_BAR_H;

// Primitives -------------------------------------------------------------
void clear();                       // clear the panel (no refresh yet)
void refresh(bool full = false);    // push the framebuffer; full = full refresh
void text(int16_t x, int16_t y, const String &s, uint8_t size = 2, bool bold = false);
void textCentered(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size = 2, bool bold = false);
// Word-wrap into width w; returns the number of lines drawn.
int textWrapped(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size = 2, uint8_t lineH = 0);
void rect(int16_t x, int16_t y, int16_t w, int16_t h, bool filled = false);
// Solid fill, black (default) or white. Used e.g. for QR modules
// + quiet zone on the Upload screen.
void filledRect(int16_t x, int16_t y, int16_t w, int16_t h, bool black = true);
void line(int16_t x1, int16_t y1, int16_t x2, int16_t y2);
void hline(int16_t x, int16_t y, int16_t w);
void circle(int16_t x, int16_t y, int16_t r, bool filled = false);
void progressBar(int16_t x, int16_t y, int16_t w, int16_t h, float frac);

// Widgets ----------------------------------------------------------------
void statusBar(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
void tile(int16_t x, int16_t y, int16_t w, int16_t h, const String &title, const String &subtitle);
void button(int16_t x, int16_t y, int16_t w, int16_t h, const String &label, bool selected = false);
void checkbox(int16_t x, int16_t y, const String &label, bool checked);
void header(const String &title);  // screen title under the status bar
void footerHint(const String &hint);  // small hint at the bottom of the content area
void toast(const String &msg);     // short centred message
void flashBlack(uint32_t ms);      // full black flash (Timer Done signal)

// Text helpers -----------------------------------------------------------
// Approximate character width for a size, for layout math.
int16_t charWidth(uint8_t size);
// Split s into lines that fit width w (by words). Used by textWrapped.
int wrapLines(const String &s, int16_t w, uint8_t size, String *outLines, int maxLines);

}  // namespace Ui
}  // namespace eink
