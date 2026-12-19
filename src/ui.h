#pragma once
//
// ui.h — display abstraction for all app screens.
//
// Every app screen draws through Ui:: into a portrait 540x960 4bpp
// framebuffer; Ui::refresh() pushes it to the panel via Hw::
// (epdiy, parallel bus — GxEPD2 cannot drive the ED047TC1).
// See src/hw.h for the board architecture and pin sources.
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
void begin();                       // allocate the framebuffer
// Direct access to the portrait 4bpp framebuffer (W*H/2 bytes,
// high nibble = left pixel, 0 = black, 15 = white), or nullptr if
// allocation failed. For full-screen images that already are in
// framebuffer layout (the sleep photo, src/sleep_photo.*): stream
// the file straight in, overlay text with the primitives above,
// then refresh(true). Callers must not free or resize it.
uint8_t *framebuffer();
void clear();                       // clear the panel (no refresh yet)
void refresh(bool full = false);    // push the framebuffer; full = full refresh
void text(int16_t x, int16_t y, const String &s, uint8_t size = 2, bool bold = false);
void textWhite(int16_t x, int16_t y, const String &s, uint8_t size = 2, bool bold = false);  // on black
void textCentered(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size = 2, bool bold = false);
// Word-wrap into width w; returns the number of lines drawn.
int textWrapped(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size = 2, uint8_t lineH = 0);
void rect(int16_t x, int16_t y, int16_t w, int16_t h, bool filled = false);
// Solid fill, black (default) or white. Used e.g. for QR modules
// + quiet zone on the Upload screen.
void filledRect(int16_t x, int16_t y, int16_t w, int16_t h, bool black = true);
// Grey fill, level 0 = black .. 15 = white (panel has 16 grey
// levels). Used for the Reader light-grey theme + cover placeholders.
void greyRect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t level);
// Draw a raw 4bpp grey image (srcW x srcH, high nibble = left
// pixel, 0 = black .. 15 = white) scaled nearest-neighbour into
// x/y/w/h. Used for book covers (src/book_cover.*).
void greyImage(int16_t x, int16_t y, int16_t w, int16_t h,
               const uint8_t *raw4bpp, int16_t srcW, int16_t srcH);
// Text with extra letter/word spacing (Reader dyslexia preset).
// letterExtraPx is added after every character, wordExtraPx
// after every space. bold thickens the 5x7 glyphs by 1px.
void textSpaced(int16_t x, int16_t y, const String &s, uint8_t size,
                int16_t letterExtraPx, int16_t wordExtraPx,
                bool bold = false);
// Reader body text in a chosen font family: 0 = Sans (classic
// 5x7), 1 = Serif, 2 = Mono (src/reader_fonts.h, DejaVu-derived
// bitmaps with per-glyph advances). UTF-8 aware: Latin-1 plus
// common punctuation render properly, anything else shows '?'.
// letter/word extra spacing match textSpaced (dyslexia preset).
void textReader(int16_t x, int16_t y, const String &s, uint8_t size,
                uint8_t family, int16_t letterExtraPx = 0,
                int16_t wordExtraPx = 0, bool bold = false);
// Pixel width of s in a Reader font family (for width-based
// line wrapping in reader.cpp). Includes extra spacing.
int16_t readerTextWidth(const String &s, uint8_t size, uint8_t family,
                        int16_t letterExtraPx = 0,
                        int16_t wordExtraPx = 0);
// Inverted drawing (white-on-black) for the Reader dark theme.
// Affects text/rect/line/circle until setInverted(false); callers
// must reset it before returning so other screens stay normal.
// Real display: swap GxEPD_BLACK/GxEPD_WHITE foreground/background.
void setInverted(bool inverted);
bool inverted();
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
void flashBlack(uint32_t ms);
void drawTestPattern();  // orientation/grey/touch bring-up screen      // full black flash (Timer Done signal)

// Text helpers -----------------------------------------------------------
// Approximate character width for a size, for layout math.
int16_t charWidth(uint8_t size);
// Split s into lines that fit width w (by words). Used by textWrapped.
int wrapLines(const String &s, int16_t w, uint8_t size, String *outLines, int maxLines);

}  // namespace Ui
}  // namespace eink
