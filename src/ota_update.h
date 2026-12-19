#pragma once
//
// ota_update.h — Settings -> Software update (over-the-air).
//
// Flow: the screen shows the installed FIRMWARE_VERSION (config.h)
// and a "Check for updates" button. Checking fetches the manifest
//   HOSTED_BASE_URL + FIRMWARE_MANIFEST_PATH
//   (default: <hosted>/firmware/version.json)
// which is a small JSON file the assistant/host publishes:
//   {"version": "1.0.1",
//    "url": "https://.../firmware.bin",   // or "/firmware/x.bin",
//                                          // relative to HOSTED_BASE_URL
//    "notes": "what changed",
//    "sha256": "<hex sha256 of the .bin>"} // optional but recommended
// If the manifest version is newer (dotted-number compare), the
// screen shows it + notes and an "Install update" button. Nothing
// downloads or installs without that tap.
//
// Install streams the .bin over WiFi into the inactive OTA app
// partition via the ESP32 Arduino Update library, with progress on
// screen. Safety / never-brick rules:
//   - The running firmware is never overwritten; Update only marks
//     the new partition bootable after a complete, valid write
//     (Update.end). Any failure aborts and the device keeps
//     booting the old firmware — no reboot into a half image.
//   - The first byte must be the ESP32 image magic (0xE9).
//   - If the manifest carries sha256, it is verified (mbedtls)
//     over the downloaded bytes BEFORE Update.end; a mismatch
//     aborts. Without sha256 the image is still validated by
//     Update itself, but a corrupted-in-a-valid-looking-way
//     download is only caught by that — publish sha256.
//   - HTTPS is used when the URL is https://, but certificates are
//     not pinned/verified (Arduino HTTPClient default for a bare
//     URL, same as the hosted-JSON fetch). sha256 in a manifest
//     fetched over the same channel proves the .bin matches the
//     manifest, not who published it. Treat the hosted page as
//     trusted infrastructure; do not point HOSTED_BASE_URL at a
//     host you do not control.
//   - On success the device shows "rebooting" and restarts into
//     the new firmware. Settings/books on SD+NVS are untouched.
//
// Partitions: platformio.ini uses default_16MB.csv, which already
// has two 6.25 MB OTA app slots (app0/app1) + otadata — no custom
// table needed. The FIRST OTA-capable firmware must still be
// flashed by USB cable (there is nothing to update from before
// that); after that, updates can come over WiFi. The .bin must fit
// one 6.25 MB slot (current build is ~1.6 MB).
//

#include <Arduino.h>

namespace eink {

// Draw the Software update screen (status bar, current version,
// state: idle / checking result / available / error, buttons).
// Remembers time/battery/wifi for the blocking check/install
// progress redraws.
void otaDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);

// Tap handler. Returns 0 = nothing, 1 = redraw, 2 = leave to
// Settings (Back button). Check/install taps block while they run
// (progress is drawn from inside); install success reboots and
// never returns.
int otaTap(int16_t x, int16_t y);

}  // namespace eink
