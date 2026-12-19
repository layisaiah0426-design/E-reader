#pragma once
//
// config.h — pins, WiFi placeholders, hosted data URL, constants.
// No real passwords in this file. Fill in WiFi in the hotspot setup
// on first boot, or locally here for testing only — do not commit
// real passwords.
//

#include <Arduino.h>

// ---------------------------------------------------------------- display
// 4.7" ED047TC1, 540 x 960, 16 grey levels
static const uint16_t DISPLAY_WIDTH  = 540;
static const uint16_t DISPLAY_HEIGHT = 960;
static const uint8_t  GREY_LEVELS    = 16;

// Full refresh every N page turns — partial refresh for a long time
// leaves ghosting and can cause irreversible damage.
static const uint8_t FULL_REFRESH_EVERY_N_TURNS = 4;

// ---------------------------------------------------------------- buttons
// Lite buttons (LilyGo wiki): RST + SIR_io0 + io21.
// RST and BOOT/io0 are NOT daily buttons (reset / flashing only).
static const uint8_t PIN_BUTTON_IO21 = 21;  // user button: warm backlight on/off
static const uint8_t PIN_BUTTON_BOOT = 0;   // BOOT / io0 — download mode only

// Capacitive Home circle below the screen — reported by the GT911
// touch controller, not a GPIO. See e-ink-display.ino touch handling.
static const uint16_t HOME_CIRCLE_CENTER_X = 270;
static const uint16_t HOME_CIRCLE_CENTER_Y = 985;  // below the 960px panel, in bezel
static const uint16_t HOME_CIRCLE_RADIUS   = 28;

// Power button: side button, handled by the PMIC / sleep wake.
// Press = sleep to photo + time/date. No auto timeout (see DESIGN.md).

// ---------------------------------------------------------------- backlight
static const uint8_t PIN_BACKLIGHT_EN = 11;  // BL_EN on the Pro/Lite boards
static const uint8_t BACKLIGHT_DEFAULT_BRIGHTNESS = 128;  // 0-255

// ---------------------------------------------------------------- touch / SD
// GT911 capacitive touch, I2C, 0x5D (see LilyGo-EPD47 touch example).
// TF / microSD slot — books live on the card, in /books/.
// SD CS pin is board-defined in the LilyGo library; do not hard-code
// it here without checking the Lite pinmap.
static const char BOOKS_DIR[] = "/books";

// ---------------------------------------------------------------- WiFi
// Remembered networks — Las Vegas home + Rexburg apartment.
// Fill these in locally, or use hotspot setup on first boot.
// The device tries each saved network and connects to whichever it sees.
static const char WIFI_SSID_HOME[]     = "";  // Las Vegas home
static const char WIFI_PASS_HOME[]     = "";
static const char WIFI_SSID_REXBURG[]  = "";  // Rexburg apartment
static const char WIFI_PASS_REXBURG[]  = "";

// Hotspot setup (first boot, no saved WiFi)
static const char SETUP_AP_SSID[] = "EINK-SETUP";
static const char SETUP_AP_PASS[] = "";  // open AP for setup

// Book upload (Reader -> Upload books): served on known WiFi when
// available; otherwise the device makes this AP and the phone joins
// it to upload your own .epub/.txt/.pdf files. Only while that screen is
// open. See src/book_upload.h.
static const char UPLOAD_AP_SSID[] = "EINK-UPLOAD";
static const char UPLOAD_AP_PASS[] = "";  // open AP for upload

// ---------------------------------------------------------------- hosted data
// The assistant updates this page; the device fetches it each morning
// and on tap Refresh. No Canvas / Google / Spotify / Ground News
// credentials on the device.
static const char HOSTED_BASE_URL[] = "https://example.com/eink";  // TODO: set real URL
static const char HOSTED_DATA_PATH[] = "/data.json";

// ---------------------------------------------------------------- battery
static const uint8_t BATTERY_WARN_PERCENT = 20;  // warn at 20%

// ---------------------------------------------------------------- timer
static const uint16_t TIMER_PRESETS_MIN[] = {5, 15, 25, 45};

// ---------------------------------------------------------------- hosted fetch
static const uint32_t FETCH_TIMEOUT_MS = 15000;
