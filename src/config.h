#pragma once
//
// config.h — pins, WiFi placeholders, hosted data URL, constants.
// No real passwords in this file. Fill in WiFi in the hotspot setup
// on first boot, or locally here for testing only — do not commit
// real passwords.
//
// Board: LILYGO T5 E-Paper S3 Pro Lite [K273]. Verified 2026-12-19:
// the Lite shares the Pro schematic (TPS65185 + PCA9535 + BQ25896/
// BQ27220 + GT911 + PCF8563), LoRa/GPS not fitted. Pins below are
// from Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO docs/pin_define.md and
// docs/pinmap.md (branch H752-01). The Lite wiki pin table
// (74HCT4094, io21 button, SD 16/15/11/42, I2C 18/17) is the basic
// T5-4.7 S3 dev board and does NOT apply to this device.
//

#include <Arduino.h>

// Build with the display driver (epdiy) or without it. The
// esp32-s3-lite PlatformIO env sets this to 1; the default env
// leaves it 0 so the app compiles/runs without the driver present.
#ifndef EINK_USE_EPDIY
#define EINK_USE_EPDIY 0
#endif

// Portrait orientation: 1 = panel rotated so UI top is at panel
// x=959 edge, 0 = the opposite. UNVERIFIED without hardware: if the
// first-boot test pattern (hold BOOT at power-on) is upside down,
// flip this one define — touch mapping flips with it.
#ifndef EINK_ROTATION
#define EINK_ROTATION 1
#endif

// ---------------------------------------------------------------- display
// 4.7" ED047TC1, 540 x 960 portrait (960 x 540 native), 16 grey,
// parallel bus driven by epdiy (epd_board_v7). GxEPD2 cannot drive
// this panel. E-ink data D0-D7 = GPIO 5,6,7,15,16,17,18,8;
// CKV=48 STH=41 LEH=42 STV=45 CKH=4 (owned by epdiy, listed for
// reference only — do not drive these from app code).
static const uint16_t DISPLAY_WIDTH  = 540;
static const uint16_t DISPLAY_HEIGHT = 960;
static const uint8_t  GREY_LEVELS    = 16;

// Full refresh every N page turns — partial refresh for a long time
// leaves ghosting and can cause irreversible damage.
static const uint8_t FULL_REFRESH_EVERY_N_TURNS = 4;

// ---------------------------------------------------------------- I2C bus
// One shared bus: GT911 0x5D, PCF8563 0x51, BQ27220 0x55,
// TPS65185 0x68, BQ25896 0x6B, PCA9535 0x20.
static const uint8_t PIN_I2C_SDA = 39;
static const uint8_t PIN_I2C_SCL = 40;
static const uint8_t PIN_PCA9535_INT = 38;
static const uint8_t PIN_RTC_IRQ = 2;

// ---------------------------------------------------------------- buttons
// RST (EN) + BOOT (GPIO0, download mode) + on-board function button
// S3 on PCA9535 IO1_2. There is NO io21 button on this board:
// GPIO21 is SD MISO. The function button is the backlight button
// (locked design "io21 = backlight" maps to this physical button).
static const uint8_t PIN_BUTTON_BOOT = 0;   // BOOT / io0 — download mode only

// Capacitive Home circle below the screen — GT911 capacitive key:
// status reg 0x814E bit4 HaveKey, 0 touch points (status 0x90).
// NOT a coordinate below the panel, not GPIO/PCA9535 (verified
// Dec 20, 2026: coordinate check never fired on real Lite).
static const uint16_t HOME_CIRCLE_CENTER_X = 270;
static const uint16_t HOME_CIRCLE_CENTER_Y = 985;  // below the 960px panel, in bezel
static const uint16_t HOME_CIRCLE_RADIUS   = 28;

// Power button: side button, handled by the PMIC / sleep wake.
// Press = sleep to photo + time/date. No auto timeout (see DESIGN.md).

// ---------------------------------------------------------------- backlight
// BL_EN (GPIO11) drives the PT4103B23F LED boost EN; PWM <= 1 kHz,
// 0% = off, 100% = full current (pinmap.md). Warm front light.
static const uint8_t PIN_BACKLIGHT_EN = 11;
static const uint8_t BACKLIGHT_DEFAULT_BRIGHTNESS = 128;  // 0-255

// ---------------------------------------------------------------- touch
static const uint8_t PIN_TOUCH_ADDR = 0x5D;  // GT911, INT low at reset
static const uint8_t PIN_TOUCH_INT  = 3;
static const uint8_t PIN_TOUCH_RST  = 9;

// ---------------------------------------------------------------- SD card
// TF / microSD slot — books live on the card, in /books/.
static const uint8_t PIN_SD_SCLK = 14;
static const uint8_t PIN_SD_MOSI = 13;
static const uint8_t PIN_SD_MISO = 21;
static const uint8_t PIN_SD_CS   = 12;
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

// ---------------------------------------------------------------- firmware / OTA
// Bump on every release. Settings -> Software update compares this
// against HOSTED_BASE_URL + FIRMWARE_MANIFEST_PATH, a JSON file:
//   {"version":"1.0.1","url":"https://.../firmware.bin",
//    "notes":"what changed","sha256":"<hex of the .bin, optional>"}
// "url" may be relative to HOSTED_BASE_URL. See src/ota_update.h.
static const char FIRMWARE_VERSION[] = "1.0.0";
static const char FIRMWARE_MANIFEST_PATH[] = "/firmware/version.json";

// ---------------------------------------------------------------- sleep photo
// Power button = this photo full-bleed + time/date (no auto
// timeout). The photo is a raw 540x960 4bpp framebuffer file
// (259200 bytes, high nibble = left pixel, 0 = black, 15 = white)
// on the TF card root -- NOT embedded in the firmware, so it can be
// swapped without reflashing and the personal photo never has to
// be committed. Generate it with tools/make_sleep_photo.py and
// copy data/sleep-photo.raw to the card as /sleep-photo.raw.
// Missing/wrong-size file = drawn placeholder + instructions.
static const char SLEEP_PHOTO_PATH[] = "/sleep-photo.raw";
static const uint32_t SLEEP_PHOTO_BYTES = 540UL * 960UL / 2UL;  // 259200

// ---------------------------------------------------------------- battery
static const uint8_t BATTERY_WARN_PERCENT = 20;  // warn at 20%

// ---------------------------------------------------------------- timer
static const uint16_t TIMER_PRESETS_MIN[] = {5, 15, 25, 45};

// ---------------------------------------------------------------- hosted fetch
static const uint32_t FETCH_TIMEOUT_MS = 15000;
