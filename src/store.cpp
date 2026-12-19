//
// store.cpp — persistence implementation.
// NVS (Preferences) for small state; SD file for the capture queue.
//

#include "store.h"
#include "hw.h"
#include "timeutil.h"

#include <Preferences.h>
#include <SD.h>
#include <FS.h>
#include <ArduinoJson.h>
#include <esp_idf_version.h>
#include <nvs.h>

namespace eink {
namespace Store {

namespace {
Preferences prefs;
bool prefsBegun = false;
bool sdOk = false;
const char *CAPTURES_PATH = "/captures.json";

bool beginPrefs() {
  if (prefsBegun) return true;
  prefsBegun = prefs.begin("eink", false);
  return prefsBegun;
}

String nvsKey(const String &game) {
  String k = "game_";
  k += game;
  return k;
}
}  // namespace

bool begin() {
  beginPrefs();
  // Board SPI pins (SCK=14 MISO=21 MOSI=13 CS=12) via Hw.
  sdOk = Hw::sdBegin();
  Serial.print("Store: SD ");
  Serial.println(sdOk ? "ok" : "not available (captures use NVS)");
  return prefsBegun;
}

bool sdAvailable() { return sdOk; }

bool refreshSd() {
  if (sdOk) return true;
  sdOk = Hw::sdBegin();
  Serial.print("Store: SD retry ");
  Serial.println(sdOk ? "ok" : "still not available");
  return sdOk;
}

bool saveJson(const char *key, const String &json) {
  if (!beginPrefs()) return false;
  return prefs.putString(key, json) > 0;
}

String loadJson(const char *key, const String &def) {
  if (!beginPrefs()) return def;
  return prefs.getString(key, def);
}

String settingsJson(const Settings &s) {
  JsonDocument doc;
  doc["fontSize"] = s.fontSize;
  doc["readerScrollMode"] = s.readerScrollMode;
  doc["backlightOn"] = s.backlightOn;
  doc["backlightBrightness"] = s.backlightBrightness;
  doc["batteryWarnPercent"] = s.batteryWarnPercent;
  doc["morningFetchEnabled"] = s.morningFetchEnabled;
  doc["newsShowSummary"] = s.newsShowSummary;
  doc["flashcardMode"] = s.flashcardMode;
  doc["flashcardDailyGoal"] = s.flashcardDailyGoal;
  doc["ambientDeck"] = s.ambientDeck;
  doc["calendarDefaultView"] = s.calendarDefaultView;
  doc["timerFlashOnDone"] = s.timerFlashOnDone;
  doc["readerLineSpacing"] = s.readerLineSpacing;
  doc["readerMargin"] = s.readerMargin;
  doc["readerJustify"] = s.readerJustify;
  doc["readerTheme"] = s.readerTheme;
  doc["readerPageAnim"] = s.readerPageAnim;
  doc["readingGoalMin"] = s.readingGoalMin;
  doc["libraryCoverView"] = s.libraryCoverView;
  doc["librarySort"] = s.librarySort;
  doc["libraryFilter"] = s.libraryFilter;
  doc["readerDyslexiaPreset"] = s.readerDyslexiaPreset;
  doc["readerRuler"] = s.readerRuler;
  doc["readerFontFamily"] = s.readerFontFamily;
  String out;
  serializeJson(doc, out);
  return out;
}

bool saveSettings(const Settings &s) {
  return saveJson("settings", settingsJson(s));
}

Settings loadSettings() {
  Settings s;
  String raw = loadJson("settings", "");
  if (raw.length() == 0) return s;
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return s;  // corrupt: defaults
  s.fontSize = doc["fontSize"] | 2;
  s.readerScrollMode = doc["readerScrollMode"] | false;
  s.backlightOn = doc["backlightOn"] | false;
  s.backlightBrightness = doc["backlightBrightness"] | 128;
  s.batteryWarnPercent = doc["batteryWarnPercent"] | 20;
  s.morningFetchEnabled = doc["morningFetchEnabled"] | true;
  s.newsShowSummary = doc["newsShowSummary"] | true;
  s.flashcardMode = doc["flashcardMode"] | 2;  // FSRS is the default mode
  s.flashcardDailyGoal = doc["flashcardDailyGoal"] | 20;
  s.ambientDeck = doc["ambientDeck"] | "";
  s.calendarDefaultView = doc["calendarDefaultView"] | 0;
  s.timerFlashOnDone = doc["timerFlashOnDone"] | true;
  // Defaults below also cover old saved JSON without these keys.
  s.readerLineSpacing = doc["readerLineSpacing"] | 1;
  s.readerMargin = doc["readerMargin"] | 1;
  s.readerJustify = doc["readerJustify"] | false;
  s.readerTheme = doc["readerTheme"] | 0;
  s.readerPageAnim = doc["readerPageAnim"] | 0;
  s.readingGoalMin = doc["readingGoalMin"] | 20;
  s.libraryCoverView = doc["libraryCoverView"] | false;
  s.librarySort = doc["librarySort"] | 0;
  s.libraryFilter = doc["libraryFilter"] | 0;
  s.readerDyslexiaPreset = doc["readerDyslexiaPreset"] | false;
  s.readerRuler = doc["readerRuler"] | false;
  s.readerFontFamily = doc["readerFontFamily"] | 0;
  if (s.readerFontFamily > 2) s.readerFontFamily = 0;
  return s;
}

// NVS keys are capped at 15 chars: "habitYYYY-MM-DD" is exactly
// 15. (The old "habit_YYYY-MM-DD" was 16 and silently never
// saved; load falls back to it just in case.)
String habitKey(const String &dateKeyStr) { return "habit" + dateKeyStr; }

bool saveHabitDay(const String &dateKeyStr, uint8_t bits) {
  if (!beginPrefs()) return false;
  return prefs.putUChar(habitKey(dateKeyStr).c_str(), bits) > 0;
}

uint8_t loadHabitDay(const String &dateKeyStr) {
  if (!beginPrefs()) return 0;
  uint8_t bits = prefs.getUChar(habitKey(dateKeyStr).c_str(), 0);
  if (bits == 0)
    bits = prefs.getUChar(("habit_" + dateKeyStr).c_str(), 0);
  return bits;
}

namespace {
// NVS entry iteration: IDF 5 changed find/next to esp_err_t
// out-param style; IDF 4.4 (lite env) returns the iterator.
nvs_iterator_t nvsFind(nvs_type_t type) {
  nvs_iterator_t it = nullptr;
#if ESP_IDF_VERSION_MAJOR >= 5
  if (nvs_entry_find("nvs", "eink", type, &it) != ESP_OK) return nullptr;
#else
  it = nvs_entry_find("nvs", "eink", type);
#endif
  return it;
}
nvs_iterator_t nvsNext(nvs_iterator_t it) {
#if ESP_IDF_VERSION_MAJOR >= 5
  return nvs_entry_next(&it) == ESP_OK ? it : nullptr;
#else
  return nvs_entry_next(it);
#endif
}
}  // namespace

std::vector<HabitDay> habitDays() {
  std::vector<HabitDay> days;
  if (!beginPrefs()) return days;
  nvs_iterator_t it = nvsFind(NVS_TYPE_U8);
  while (it != nullptr) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    String key = info.key;  // copy before advancing the iterator
    it = nvsNext(it);
    if (key.startsWith("habit") && key.length() == 15) {
      HabitDay d;
      d.date = key.substring(5);
      d.bits = prefs.getUChar(key.c_str(), 0);
      if (d.bits != 0) days.push_back(d);
    }
  }
  return days;
}

std::vector<std::pair<String, String>> nvsStringEntries(
    const String &prefix) {
  std::vector<std::pair<String, String>> out;
  if (!beginPrefs()) return out;
  nvs_iterator_t it = nvsFind(NVS_TYPE_STR);
  while (it != nullptr) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    String key = info.key;
    it = nvsNext(it);
    if (key.startsWith(prefix))
      out.push_back({key, prefs.getString(key.c_str(), "")});
  }
  return out;
}

int habitStreak(const String &dateKeyStr, uint8_t habitBit, int maxDays) {
  int streak = 0;
  String key = dateKeyStr;
  for (int i = 0; i < maxDays; i++) {
    if ((loadHabitDay(key) & habitBit) == 0) break;
    streak++;
    key = addDays(key, -1);
  }
  return streak;
}

// -- captures -------------------------------------------------------------
namespace {
String capturesToJson(const std::vector<CaptureNote> &notes) {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const auto &n : notes) {
    JsonObject o = arr.add<JsonObject>();
    o["text"] = n.text;
    o["created"] = n.createdIso;
    o["synced"] = n.synced;
  }
  String out;
  serializeJson(doc, out);
  return out;
}

std::vector<CaptureNote> capturesFromJson(const String &raw) {
  std::vector<CaptureNote> notes;
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return notes;
  for (JsonObject o : doc.as<JsonArray>()) {
    CaptureNote n;
    n.text = o["text"] | "";
    n.createdIso = o["created"] | "";
    n.synced = o["synced"] | false;
    if (n.text.length() > 0) notes.push_back(n);
  }
  return notes;
}
}  // namespace

std::vector<CaptureNote> loadCaptures() {
  if (sdOk) {
    File f = SD.open(CAPTURES_PATH, FILE_READ);
    if (f) {
      String raw = f.readString();
      f.close();
      return capturesFromJson(raw);
    }
  }
  return capturesFromJson(loadJson("captures", "[]"));
}

bool queueCapture(const CaptureNote &note) {
  std::vector<CaptureNote> notes = loadCaptures();
  notes.push_back(note);
  String raw = capturesToJson(notes);
  if (sdOk) {
    File f = SD.open(CAPTURES_PATH, FILE_WRITE);
    if (f) { f.print(raw); f.close(); return true; }
  }
  return saveJson("captures", raw);
}

bool markCapturesSynced() {
  std::vector<CaptureNote> notes = loadCaptures();
  for (auto &n : notes) n.synced = true;
  String raw = capturesToJson(notes);
  if (sdOk) {
    File f = SD.open(CAPTURES_PATH, FILE_WRITE);
    if (f) { f.print(raw); f.close(); return true; }
  }
  return saveJson("captures", raw);
}

bool clearSyncedCaptures() {
  std::vector<CaptureNote> notes = loadCaptures();
  std::vector<CaptureNote> keep;
  for (const auto &n : notes) if (!n.synced) keep.push_back(n);
  String raw = capturesToJson(keep);
  if (sdOk) {
    File f = SD.open(CAPTURES_PATH, FILE_WRITE);
    if (f) { f.print(raw); f.close(); return true; }
  }
  return saveJson("captures", raw);
}

// -- games ----------------------------------------------------------------
bool saveGame(const String &game, const String &stateJson) {
  return saveJson(nvsKey(game).c_str(), stateJson);
}

String loadGame(const String &game) {
  return loadJson(nvsKey(game).c_str(), "");
}

bool clearGame(const String &game) {
  if (!beginPrefs()) return false;
  return prefs.remove(nvsKey(game).c_str());
}

}  // namespace Store
}  // namespace eink
