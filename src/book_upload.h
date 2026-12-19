#pragma once
//
// book_upload.h — Upload your own books to the device yourself.
//
// Reachable from the Reader book list ("Upload books" button) and
// from Settings / Reader per-app settings ("Upload books" and
// "Backup / restore" rows, both open this page).
// No assistant / hosted page in the middle: the device itself
// serves a small local web page.
//
// How it works (bookUploadBegin):
//   1. SD card check first — no card, no server, clear message on
//      screen (books live in BOOKS_DIR "/books" on the TF card).
//   2. If WiFi is already connected, or a saved network (Las Vegas /
//      Rexburg, via wifi_setup Preferences) is in range, the page
//      is served on that network.
//   3. Otherwise the device starts its own open access point
//      (UPLOAD_AP_SSID "EINK-UPLOAD", same pattern as the EINK-SETUP
//      hotspot) with captive-portal DNS; join it on the phone first.
//   Either way the Upload screen shows a QR code encoding the exact
//   upload URL (http://<device-IP>/ or http://192.168.4.1/) — scan
//   it with the phone camera to open the page — with the URL and
//   short instructions as text too. If QR generation ever fails,
//   the screen falls back to the big text URL. The screen also
//   shows a random 4-digit PIN, new every session: the web page
//   asks for it once, keeps it in page JS, and sends it with every
//   upload / delete / list request (X-Upload-Pin header; a pin form
//   field for the no-JS forms). The QR code only opens the locked
//   page — no book names, uploads or deletes without the PIN.
//   Wrong PIN = clear 403 error, no file written or deleted;
//   10 wrong tries pause PIN checks for 30 s.
//
// The web page has a drag-and-drop zone (tap = file picker on a
// phone): drop/choose several .epub/.txt/.pdf files (your own
// files) and they upload one after another with a progress bar
// each; a plain multipart form remains as the no-JS fallback.
// Other extensions are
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
// same WiFi (or in range of the open EINK-UPLOAD AP) can open the
// page, but upload/list/delete need the session PIN shown only on
// the device screen. It is a 4-digit PIN over plain local HTTP —
// a shoulder-surfing / casual-neighbour guard, not real security
// against someone sniffing the network; exit the screen when
// done (the PIN dies with the session). Nothing is sent to the
// internet and no book content is downloaded or hosted here.
//
// Backup & restore: the page also downloads a backup ZIP
// (GET /backup, optional books+covers) and restores one
// (POST /restore validates + summarises, POST /restore-apply
// applies) — PIN required both ways, see backup.h.
//
// Cover pictures: the page can also set a book's cover — an
// optional picture for the next uploaded book, and per-book
// choose/preview/remove in the list. The browser centre-crops
// the chosen image to 180x270, dithers it to 16 greys and POSTs
// the raw 4bpp bytes to /cover (PIN required, exact-size
// validated) into /books/.covers/ — see book_cover.h. Deleting
// a book deletes its cover too.
//
// Format note: uploaded .epub files open in the Reader, including
// the usual DEFLATED (compressed) entries — see reader.h. TXT
// always opens. PDF opens as extracted text (best-effort; scanned
// PDFs have no text — see pdf_text.h).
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
String bookUploadPin();    // session PIN shown on screen, "" if inactive

// Draw the Upload screen (status bar, instructions, QR code of the
// upload URL + URL as text, last upload result, Exit button)
// through Ui::.
void bookUploadDraw(const String &timeStr, uint8_t batteryPct);

// Tap handler. Returns true only if the Exit button was tapped
// (caller stops the server and returns to the Reader, which
// re-scans /books).
bool bookUploadTap(int16_t x, int16_t y);

}  // namespace eink
