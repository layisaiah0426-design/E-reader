#pragma once
//
// book_upload.h — Upload your own books to the device yourself.
//
// Reachable from the Reader book list ("Upload books" button) and
// from Settings / Reader per-app settings ("Upload books" row).
// No assistant / hosted page in the middle: the device itself
// serves a small local web page.
//
// How it works (bookUploadBegin):
//   1. SD card check first — no card, no server, clear message on
//      screen (books live in BOOKS_DIR "/books" on the TF card).
//   2. If WiFi is already connected, or a saved network (Las Vegas /
//      Rexburg, via wifi_setup Preferences) is in range, the page
//      is served on that network and the screen shows its
//      http://<device-IP>/ URL — open it on a phone/laptop on the
//      same WiFi.
//   3. Otherwise the device starts its own open access point
//      (UPLOAD_AP_SSID "EINK-UPLOAD", same pattern as the EINK-SETUP
//      hotspot) with captive-portal DNS; join it on the phone and
//      open http://192.168.4.1/.
//
// The web page is a plain HTML multipart form accepting ONE .epub
// or .txt file at a time (your own files). Other extensions are
// rejected, the filename is sanitised (basename only, no path
// traversal), and the upload is streamed in chunks to a temp file
// on the SD card, then renamed into "/books" — the exact folder
// readerListBooks() scans — so the Reader picks it up on re-entry
// with no reboot. A name that already exists is kept as
// "name-1.ext" etc. instead of overwriting. The page also lists
// the books currently on the card, each with a Delete button.
//
// The server (and the AP, if started) runs ONLY while the Upload
// screen is open. Exit button / Home circle / nav Back stops it.
// Locked rules stand: no auto timeout to the photo, power button =
// photo + time/date (stops the server first), Home = Home, io21 =
// backlight.
//
// Security note: while the Upload screen is open, anyone on the
// same WiFi (or in range of the open EINK-UPLOAD AP) could open the
// page and upload/delete a book. That is the standard ESP32 local
// upload pattern; exit the screen when done. Nothing is sent to
// the internet and no book content is downloaded or hosted here.
//
// EPUB note: uploading an .epub stores it on the card, but this
// build's Reader still only opens STORED (uncompressed) EPUB
// entries — a DEFLATED EPUB shows "convert to TXT" (see reader.h).
// TXT always opens.
//

#include <Arduino.h>

namespace eink {

// Start the upload screen's server (or record the no-SD / no-WiFi
// state for bookUploadDraw to show). Blocks up to ~15 s while
// trying saved WiFi networks. Returns true if the web page is up.
// Safe to call again while already active (no-op, returns state).
bool bookUploadBegin();

// Handle web clients (+ captive DNS in AP mode). Call repeatedly
// from loop() while the Upload screen is showing. Returns true
// when something changed (upload finished / book deleted) and the
// screen should redraw.
bool bookUploadLoop();

// Stop the server, and the AP/DNS if this module started them.
// Leaves a home-WiFi (station) connection up. Safe when inactive.
void bookUploadStop();

bool bookUploadActive();   // Upload screen session in progress
bool bookUploadSdReady();  // SD card present at begin()
bool bookUploadUsingAp();  // true = EINK-UPLOAD AP, false = home WiFi
String bookUploadUrl();    // "http://192.168.x.x/" or "" if not serving

// Draw the Upload screen (status bar, instructions, URL, last
// upload result, Exit button) through Ui::.
void bookUploadDraw(const String &timeStr, uint8_t batteryPct);

// Tap handler. Returns true only if the Exit button was tapped
// (caller stops the server and returns to the Reader, which
// re-scans /books).
bool bookUploadTap(int16_t x, int16_t y);

}  // namespace eink
