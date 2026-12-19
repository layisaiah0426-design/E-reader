#pragma once
//
// store.h — persistence for game saves, habits, captures, settings.
// Small state lives in NVS (Preferences); the capture queue lives in
// a file on the SD card when one is present, otherwise in NVS.
// No secrets are stored here — WiFi credentials live in the WiFi
// setup module's own Preferences namespace.
//

#include <Arduino.h>
#include <utility>
#include <vector>
#include "types.h"

namespace eink {
namespace Store {

bool begin();  // call once in setup()

// Generic small JSON blobs, keyed by name (NVS).
bool saveJson(const char *key, const String &json);
String loadJson(const char *key, const String &def = "");

// Settings (general + per-app).
bool saveSettings(const Settings &s);
Settings loadSettings();
String settingsJson(const Settings &s);  // serialised form (backup)

// All NVS string entries whose key starts with prefix, as
// (key, value) pairs. Used by backup to export reading progress
// (keys are hashed, see reader.cpp progressKey).
std::vector<std::pair<String, String>> nvsStringEntries(
    const String &prefix);

// Habits: one bitmask per date key "YYYY-MM-DD".
bool saveHabitDay(const String &dateKeyStr, uint8_t bits);
uint8_t loadHabitDay(const String &dateKeyStr);
// Streak: consecutive days (ending on dateKeyStr, or today) where
// the given habit bit was set.
int habitStreak(const String &dateKeyStr, uint8_t habitBit, int maxDays = 365);
// Every stored habit day (backup export).
struct HabitDay { String date; uint8_t bits = 0; };
std::vector<HabitDay> habitDays();

// Capture queue: notes typed on the device, waiting for Notion sync.
bool queueCapture(const CaptureNote &note);
std::vector<CaptureNote> loadCaptures();
bool markCapturesSynced();  // mark all queued notes synced (after a fetch)
bool clearSyncedCaptures();

// Game saves: one JSON blob per game name, e.g. "chess".
bool saveGame(const String &game, const String &stateJson);
String loadGame(const String &game);
bool clearGame(const String &game);

bool sdAvailable();
// Re-try SD.begin() if no card was found at boot (e.g. a card
// inserted later, before opening Upload books). True if a card is
// available now. No-op when one already is.
bool refreshSd();

}  // namespace Store
}  // namespace eink
