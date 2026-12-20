#pragma once
//
// hw.h — board hardware layer for the LILYGO T5 E-Paper S3 Pro Lite.
//
// Architecture (verified 2026-12-19): the Lite is the Pro board minus
// LoRa/GPS, sharing the Pro schematic — TPS65185 e-paper power (I2C
// 0x68), PCA9535 IO expander (0x20), BQ25896/BQ27220 battery, GT911
// touch, PCF8563 RTC, all on I2C SDA=39/SCL=40. It is NOT the basic
// T5-4.7 S3 (74HCT4094 shift register); the Lite wiki pin table that
// says so is copied from the basic board and is wrong for this device.
// Sources: Xinyuan-LilyGO/T5S3-4.7-e-paper-PRO README (Lite row:
// TPS65185 yes, GPS/LoRa no, same schematic, branch H752-01),
// docs/pin_define.md and docs/pinmap.md in that repo.
//
// The ED047TC1 panel is a parallel-bus panel: GxEPD2 (SPI) cannot
// drive it. Display refresh goes through epdiy (board definition
// epd_board_v7, display ED047TC1) when built with EINK_USE_EPDIY=1
// (the esp32-s3-lite PlatformIO env). Without it, frames are rendered
// into the Ui framebuffer and logged, so app logic still runs.
//

#include <Arduino.h>

namespace eink {
namespace Hw {

// Bring up I2C, touch, backlight PWM, expander button, battery gauge
// and (with EINK_USE_EPDIY) the epdiy display driver. Safe to call
// once from setup(). Returns true if the display driver is live.
bool begin();
bool displayReady();

// Push a portrait 540x960 4bpp framebuffer (nibble = grey level,
// 0 = black, 15 = white, high nibble = left pixel) to the panel,
// rotating into the panel's native 960x540 landscape frame.
// full=true forces a full GC16 refresh; otherwise a fast partial
// (DU) update is used, with a full refresh forced every
// FULL_REFRESH_EVERY_N_TURNS partials to limit ghosting.
void pushFrame(const uint8_t *portraitFb, bool full);

// SD card on the board SPI bus (SCK=14, MISO=21, MOSI=13, CS=12).
bool sdBegin();

// Warm front light on BL_EN (GPIO11), PWM <= 1 kHz per pinmap.md.
// brightness 0-255; on=false forces 0.
void setBacklight(bool on, uint8_t brightness);

// BQ27220 state of charge, 0-100, or -1 if the gauge did not answer.
int batteryPercent();

// Diagnostic: log BQ25896 status/fault/VBAT/VSYS/VBUS + BQ27220
// voltage/current/SOC. Call periodically; unplug transition shows
// PG_STAT/VBUS dropping while VBAT/VSYS should hold on battery.
void logPowerStatus();

// PCF8563 RTC. On success fills "h:mm AM" and "YYYY-MM-DD".
bool readRtc(String &timeStr, String &dateKey);

// Touch gestures from the GT911, already mapped to portrait
// 540x960 coordinates. HOME = tap on the capacitive Home circle
// below the panel (reported by the GT911 as a point below y=960,
// or in the home zone at the bottom centre).
struct TouchEvent {
  enum Type { NONE, TAP, SWIPE, HOME } type = NONE;
  int16_t x = 0, y = 0;    // tap point / swipe start
  int16_t x2 = 0, y2 = 0;  // swipe end
};
TouchEvent pollTouch();

// On-board function button (PCA9535 IO1_2 — there is no GPIO21
// button on this board; GPIO21 is SD MISO). Returns true once per
// tap (press + release). This is the backlight button.
bool pollUserButtonTap();

// Log every I2C address that answers (bring-up diagnostic).
void i2cScanLog();

}  // namespace Hw
}  // namespace eink
