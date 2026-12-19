#pragma once
//
// sleep_photo.h — the power-button / off screen: Isaiah + Shelby
// snow photo full-bleed (540x960, 16 grey) with time/date on top.
//
// Locked rules: power button = photo + time/date, NO auto timeout
// to this screen, tap / Home circle wakes to Home. This module only
// draws; the sketch owns when it is shown (sleepToPhoto()).
//
// Where the photo lives: a raw 4bpp framebuffer file on the TF
// card, SLEEP_PHOTO_PATH "/sleep-photo.raw" (config.h) — exactly
// SLEEP_PHOTO_BYTES (540*960/2 = 259200) bytes, row-major, high
// nibble = left pixel, nibble = grey 0 (black) .. 15 (white), the
// same layout as Ui's framebuffer. It is deliberately NOT embedded
// in the firmware: a 259 KB generated header would bloat the repo,
// the photo is personal (never has to be committed), and an SD
// file can be swapped without reflashing. Generate it from the
// original photo with tools/make_sleep_photo.py (centre-crop 9:16,
// resize 540x960, Floyd-Steinberg dither to 16 grey levels), which
// writes data/sleep-photo.raw — copy that to the card root.
//
// If the card/file is missing or the size is wrong, a drawn
// placeholder (grey hills + sun) with copy instructions is shown
// instead, still with time/date — never a blank or garbled screen.
//

#include <Arduino.h>

namespace eink {

// Draw the sleep screen and push a full refresh. timeStr is
// "h:mm AM" style, dateKey "YYYY-MM-DD" (shown as e.g.
// "Sat, Dec 19, 2026" when it parses). Returns true if the real
// photo was drawn, false if the placeholder was.
bool sleepPhotoDraw(const String &timeStr, const String &dateKey);

}  // namespace eink
