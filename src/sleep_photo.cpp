//
// sleep_photo.cpp — power/off screen: SD sleep photo + time/date.
// See sleep_photo.h for the file format and why it lives on SD.
//

#include "sleep_photo.h"

#include <FS.h>
#include <SD.h>

#include "config.h"
#include "store.h"
#include "timeutil.h"
#include "ui.h"

namespace eink {
namespace {

// "2026-12-19" -> "Sat, Dec 19, 2026"; unparsable keys pass through.
String prettyDate(const String &dateKey) {
  DateParts p;
  if (!parseIso(dateKey, p) || p.year <= 0) return dateKey;
  static const char *kWeekday[7] = {"Sun", "Mon", "Tue", "Wed",
                                    "Thu", "Fri", "Sat"};
  int wd = weekday(p.year, p.month, p.day);
  if (wd < 0 || wd > 6) return dateKey;
  return String(kWeekday[wd]) + ", " + shortDate(p) + ", " +
         String(p.year);
}

// Centred text with a white halo, readable over any photo tones.
void haloTextCentered(int16_t y, const String &s, uint8_t size) {
  int16_t tw = (int16_t)s.length() * Ui::charWidth(size);
  int16_t x = (Ui::W - tw) / 2;
  if (x < 0) x = 0;
  for (int16_t dy = -2; dy <= 2; dy += 2) {
    for (int16_t dx = -2; dx <= 2; dx += 2) {
      if (dx == 0 && dy == 0) continue;
      Ui::textWhite(x + dx, y + dy, s, size, true);
    }
  }
  Ui::text(x, y, s, size, true);
}

void overlayTimeDate(const String &timeStr, const String &dateKey) {
  // Top of the snow photo is bright; the halo keeps this readable
  // on a darker replacement photo too.
  haloTextCentered(26, timeStr, 4);
  haloTextCentered(72, prettyDate(dateKey), 2);
  haloTextCentered(Ui::H - 40, "tap to wake", 1);
}

// Stream /sleep-photo.raw straight into the Ui framebuffer (same
// 4bpp layout). False unless the file is exactly the right size
// and reads in full — a partial/garbled frame is never shown.
bool loadPhotoIntoFramebuffer() {
  uint8_t *fb = Ui::framebuffer();
  if (!fb) return false;
  if (!Store::refreshSd()) {
    Serial.println("[sleep-photo] no SD card");
    return false;
  }
  File f = SD.open(SLEEP_PHOTO_PATH, FILE_READ);
  if (!f) {
    Serial.print("[sleep-photo] not found: ");
    Serial.println(SLEEP_PHOTO_PATH);
    return false;
  }
  if ((uint32_t)f.size() != SLEEP_PHOTO_BYTES) {
    Serial.print("[sleep-photo] wrong size ");
    Serial.print((uint32_t)f.size());
    Serial.print(", want ");
    Serial.println(SLEEP_PHOTO_BYTES);
    f.close();
    return false;
  }
  uint32_t done = 0;
  while (done < SLEEP_PHOTO_BYTES) {
    size_t want = SLEEP_PHOTO_BYTES - done;
    if (want > 8192) want = 8192;
    size_t got = f.read(fb + done, want);
    if (got == 0) break;
    done += (uint32_t)got;
  }
  f.close();
  if (done != SLEEP_PHOTO_BYTES) {
    Serial.println("[sleep-photo] short read");
    return false;
  }
  return true;
}

// Drawn fallback when the photo file is absent: grey hills + sun,
// time/date, and how to add the real photo. Still a picture frame,
// never blank.
void drawPlaceholder(const String &timeStr, const String &dateKey) {
  Ui::clear();
  // Sky bands, lightest at the top.
  for (int i = 0; i < 8; i++) {
    Ui::greyRect(0, i * 60, Ui::W, 60, (uint8_t)(15 - i));
  }
  // Sun.
  Ui::greyRect(0, 480, Ui::W, Ui::H - 480, 13);  // snow field
  Ui::circle(Ui::W - 110, 190, 52, true);
  // Hills (two overlapping ridge lines over the snow field).
  for (int16_t x = 0; x < Ui::W; x += 4) {
    int16_t y1 = 520 - (x * 140) / Ui::W;
    int16_t y2 = 640 - ((Ui::W - x) * 120) / Ui::W;
    Ui::greyRect(x, y1, 4, 700 - y1, 9);
    Ui::greyRect(x, y2, 4, Ui::H - y2, 6);
  }
  overlayTimeDate(timeStr, dateKey);
  int16_t y = 730;
  Ui::greyRect(24, y - 14, Ui::W - 48, 168, 15);
  Ui::rect(24, y - 14, Ui::W - 48, 168, false);
  y += Ui::textWrapped(40, y, Ui::W - 80,
                       "Sleep photo not on the SD card yet.", 2, 24) * 24 + 8;
  Ui::textWrapped(40, y, Ui::W - 80,
                  "Copy sleep-photo.raw (from data/ in the firmware "
                  "repo) to the root of the TF card, then press "
                  "power again.", 1, 18);
}

}  // namespace

bool sleepPhotoDraw(const String &timeStr, const String &dateKey) {
  bool havePhoto = loadPhotoIntoFramebuffer();
  if (havePhoto) {
    overlayTimeDate(timeStr, dateKey);
  } else {
    drawPlaceholder(timeStr, dateKey);
  }
  Ui::refresh(true);  // full GC16: this frame may sit for days
  Serial.print("[sleep-photo] drawn: ");
  Serial.println(havePhoto ? "photo" : "placeholder");
  return havePhoto;
}

}  // namespace eink
