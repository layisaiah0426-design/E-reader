#pragma once
//
// system_apps.h — Weather, Capture, Settings, Control Center.
//
// Weather is a standalone app (not just the Digest summary): current
// conditions for Rexburg, ID plus a 5-day forecast, from the hosted
// JSON "weather" object (see parseWeatherJson).
// Capture is one-tap note capture on an on-screen QWERTY keyboard;
// notes queue in Store and sync to Notion on a later fetch.
// Settings is the general Settings app plus per-app settings hooks.
// Control Center is the drag-down panel (WiFi, backlight, Refresh,
// battery).
//
// All screens draw through Ui:: (Serial-logging stubs for now — no
// display.* / GxEPD2 calls here). Hit-test rects for keys, rows and
// panel controls are kept as static state in system_apps.cpp.
//

#include <Arduino.h>

#include "types.h"

namespace eink {

// Parse the hosted JSON "weather" object into WeatherData.
// Accepts either {"weather": {...}} or a bare weather object.
// Missing fields fall back to defaults; location defaults to
// "Rexburg, ID". Returns an empty WeatherData (empty location and
// condition) when the JSON is unparsable or has no weather object.
WeatherData parseWeatherJson(const String &json);

// Weather app: big temperature, condition, high/low, humidity, wind,
// updated-at time and a 5-day forecast row. Empty state when there
// is no weather data yet.
void weatherDraw(const WeatherData &w, const String &timeStr,
                 uint8_t batteryPct, bool wifiConnected);

// Capture app: on-screen QWERTY keyboard + queued unsynced notes.
void captureDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
// Tap handler. Returns true only when Done saved a note (queued via
// Store::queueCapture with the given created ISO time).
bool captureTap(int16_t x, int16_t y, const String &createdIso);
// The note text currently being typed (empty after a save).
String captureCurrentText();

// General Settings app: every row is tappable and cycles/changes
// its value; changes persist via Store::saveSettings. Reader
// appearance/library rows live in per-app Reader settings below
// (general keeps font size, reader mode and Upload books).
void settingsDraw(Settings &s, const String &timeStr,
                  uint8_t batteryPct, bool wifiConnected);
// Returns 0 = nothing, 1 = a setting changed (and was saved),
// 2 = "Upload books" row tapped (caller opens the upload screen),
// 3 = "Software update" row tapped (caller opens src/ota_update.*;
// the row value shows the installed FIRMWARE_VERSION).
int settingsTap(int16_t x, int16_t y, Settings &s);

// Per-app settings: draws only the settings relevant to one app.
//   Reader: font size, reader mode, line spacing, margins,
//     justify text, reader theme, page turn, reading goal,
//     library view, library sort, library filter, and
//     Upload books (action row) -- 12 rows
//   Timer: flash on done
//   News: summaries
//   Flashcards: mode (FSRS / Shuffle / In Order), daily goal,
//     ambient deck (chosen in the Flashcards picker; tap resets)
//   Calendar: default view
// Any other app name draws a "no settings" message.
void perAppSettingsDraw(const String &appName, Settings &s);
// Tap handler for the per-app rows drawn by perAppSettingsDraw.
// Returns 0 / 1 / 2 like settingsTap (2 = Upload books).
int perAppSettingsTap(int16_t x, int16_t y, const String &appName, Settings &s);

// Control Center panel (drag down from top right).
void controlCenterDraw(bool wifiConnected, const String &ssid,
                       uint8_t batteryPct, Settings &s);
// Tap handler. Returns true if a control was hit. Sets
// refreshPressed when Refresh was tapped (caller opens the Update
// picker) and wifiTogglePressed when the WiFi toggle was tapped
// (caller connects/disconnects WiFi). Backlight taps are applied
// to s directly and saved.
bool controlCenterTap(int16_t x, int16_t y, Settings &s,
                      bool &refreshPressed, bool &wifiTogglePressed);

}  // namespace eink
