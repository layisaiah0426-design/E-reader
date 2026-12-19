
//
// system_apps.cpp — Weather, Capture, Settings, Control Center.
//
// All screens draw through Ui:: only (Serial-logging stubs for now).
// No display.* / GxEPD2 calls. Full refresh every
// FULL_REFRESH_EVERY_N_TURNS redraws of a screen (config.h).
//

#include "system_apps.h"

#include "config.h"
#include "store.h"
#include "timeutil.h"
#include "ui.h"

#include <ArduinoJson.h>

namespace eink {

using namespace Ui;

namespace {

// ---------------------------------------------------------------- helpers

static bool inRect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh) {
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

// True on every FULL_REFRESH_EVERY_N_TURNS-th call of one screen.
bool fullRefreshDue(uint8_t &counter) {
  counter++;
  return (counter % FULL_REFRESH_EVERY_N_TURNS) == 0;
}

String onOff(bool v) { return v ? "On" : "Off"; }

String brightnessLabel(uint8_t b) {
  if (b <= 85) return "Low";
  if (b <= 192) return "Med";
  return "High";
}

uint8_t nextBrightness(uint8_t b) {
  if (b <= 85) return 128;   // Low -> Med
  if (b <= 192) return 255;  // Med -> High
  return 64;                 // High -> Low
}

String fontSizeLabel(uint8_t s) {
  if (s <= 1) return "Small";
  if (s >= 3) return "Large";
  return "Medium";
}

String calendarViewLabel(uint8_t v) {
  if (v == 1) return "Week";
  if (v >= 2) return "Month";
  return "Day";
}

String flashcardModeLabel(uint8_t m) {
  if (m == 2) return "FSRS";
  return m == 1 ? "In Order" : "Shuffle";
}

String lineSpacingLabel(uint8_t v) {
  if (v == 0) return "Tight";
  if (v >= 2) return "Wide";
  return "Normal";
}

String marginLabel(uint8_t v) {
  if (v == 0) return "Narrow";
  if (v >= 2) return "Wide";
  return "Normal";
}

String readerThemeLabel(uint8_t v) {
  if (v == 1) return "Grey";
  if (v >= 2) return "Dark";
  return "White";
}

String librarySortLabel(uint8_t v) {
  if (v == 1) return "Recent opened";
  if (v >= 2) return "Recent added";
  return "Title";
}

String libraryFilterLabel(uint8_t v) {
  if (v == 1) return "Reading";
  if (v == 2) return "Finished";
  if (v >= 3) return "Want to Read";
  return "All";
}

// ---------------------------------------------------------------- settings rows
// One row id per setting; shared by the full Settings app, the
// per-app hooks and (for backlight) Control Center.

enum SettingRow : uint8_t {
  ROW_FONT_SIZE = 0,
  ROW_READER_MODE,
  ROW_BACKLIGHT_ON,
  ROW_BACKLIGHT_BRIGHTNESS,
  ROW_BATTERY_WARN,
  ROW_MORNING_FETCH,
  ROW_NEWS_SUMMARY,
  ROW_FLASHCARD_MODE,
  ROW_FLASHCARD_GOAL,
  ROW_AMBIENT_DECK,
  ROW_CALENDAR_VIEW,
  ROW_TIMER_FLASH,
  ROW_READER_LINE_SPACING,
  ROW_READER_MARGIN,
  ROW_READER_JUSTIFY,
  ROW_READER_THEME,
  ROW_READER_PAGE_ANIM,
  ROW_READING_GOAL,
  ROW_LIBRARY_VIEW,
  ROW_LIBRARY_SORT,
  ROW_LIBRARY_FILTER,
  ROW_READER_DYSLEXIA,
  ROW_READER_RULER,
  ROW_READER_FONT,
  ROW_UPLOAD_BOOKS,  // action row (not a setting): opens book upload
  ROW_BACKUP_RESTORE,  // action row: opens upload page (backup/restore)
  ROW_SOFTWARE_UPDATE,  // action row: opens OTA update screen
  ROW_COUNT
};

// Largest per-app row list (Reader, below). Sizes the row-id
// buffer in perAppSettingsDraw and the g_perAppRows hit list.
static const uint8_t MAX_PER_APP_ROWS = 16;

String settingRowLabel(uint8_t row) {
  switch (row) {
    case ROW_FONT_SIZE: return "Font size";
    case ROW_READER_MODE: return "Reader mode";
    case ROW_BACKLIGHT_ON: return "Backlight";
    case ROW_BACKLIGHT_BRIGHTNESS: return "Brightness";
    case ROW_BATTERY_WARN: return "Battery warn at";
    case ROW_MORNING_FETCH: return "Morning fetch";
    case ROW_NEWS_SUMMARY: return "News summaries";
    case ROW_FLASHCARD_MODE: return "Flashcard mode";
    case ROW_FLASHCARD_GOAL: return "Flashcard goal / day";
    case ROW_AMBIENT_DECK: return "Ambient deck";
    case ROW_CALENDAR_VIEW: return "Calendar view";
    case ROW_TIMER_FLASH: return "Flash when timer done";
    case ROW_READER_LINE_SPACING: return "Line spacing";
    case ROW_READER_MARGIN: return "Margins";
    case ROW_READER_JUSTIFY: return "Justify text";
    case ROW_READER_THEME: return "Reader theme";
    case ROW_READER_PAGE_ANIM: return "Page turn";
    case ROW_READING_GOAL: return "Reading goal";
    case ROW_LIBRARY_VIEW: return "Library view";
    case ROW_LIBRARY_SORT: return "Library sort";
    case ROW_LIBRARY_FILTER: return "Library filter";
    case ROW_READER_DYSLEXIA: return "Dyslexia-friendly";
    case ROW_READER_RULER: return "Reading ruler";
    case ROW_READER_FONT: return "Font";
    case ROW_UPLOAD_BOOKS: return "Upload books";
    case ROW_BACKUP_RESTORE: return "Backup / restore";
    case ROW_SOFTWARE_UPDATE: return "Software update";
    default: return "";
  }
}

String settingRowValue(uint8_t row, const Settings &s) {
  switch (row) {
    case ROW_FONT_SIZE: return fontSizeLabel(s.fontSize);
    case ROW_READER_MODE: return s.readerScrollMode ? "Scroll" : "Page";
    case ROW_BACKLIGHT_ON: return onOff(s.backlightOn);
    case ROW_BACKLIGHT_BRIGHTNESS: return brightnessLabel(s.backlightBrightness);
    case ROW_BATTERY_WARN: return String(s.batteryWarnPercent) + "%";
    case ROW_MORNING_FETCH: return onOff(s.morningFetchEnabled);
    case ROW_NEWS_SUMMARY: return onOff(s.newsShowSummary);
    case ROW_FLASHCARD_MODE: return flashcardModeLabel(s.flashcardMode);
    case ROW_FLASHCARD_GOAL: return String(s.flashcardDailyGoal);
    case ROW_AMBIENT_DECK:
      return s.ambientDeck.length() == 0 ? "All decks" : s.ambientDeck;
    case ROW_CALENDAR_VIEW: return calendarViewLabel(s.calendarDefaultView);
    case ROW_TIMER_FLASH: return onOff(s.timerFlashOnDone);
    case ROW_READER_LINE_SPACING: return lineSpacingLabel(s.readerLineSpacing);
    case ROW_READER_MARGIN: return marginLabel(s.readerMargin);
    case ROW_READER_JUSTIFY: return onOff(s.readerJustify);
    case ROW_READER_THEME: return readerThemeLabel(s.readerTheme);
    case ROW_READER_PAGE_ANIM: return s.readerPageAnim ? "Flash" : "None";
    case ROW_READING_GOAL: return String(s.readingGoalMin) + " min";
    case ROW_LIBRARY_VIEW: return s.libraryCoverView ? "Covers" : "List";
    case ROW_LIBRARY_SORT: return librarySortLabel(s.librarySort);
    case ROW_LIBRARY_FILTER: return libraryFilterLabel(s.libraryFilter);
    case ROW_READER_DYSLEXIA: return onOff(s.readerDyslexiaPreset);
    case ROW_READER_RULER: return onOff(s.readerRuler);
    case ROW_READER_FONT:
      return s.readerFontFamily == 1 ? "Serif"
             : s.readerFontFamily == 2 ? "Mono" : "Sans";
    case ROW_UPLOAD_BOOKS: return "Open >";
    case ROW_BACKUP_RESTORE: return "Upload page >";
    case ROW_SOFTWARE_UPDATE: return String(FIRMWARE_VERSION) + " >";
    default: return "";
  }
}

// Apply one tap on a setting row. Returns true if it changed.
bool applySettingRow(uint8_t row, Settings &s) {
  switch (row) {
    case ROW_FONT_SIZE:
      s.fontSize = (s.fontSize >= 3) ? 1 : (uint8_t)(s.fontSize + 1);
      return true;
    case ROW_READER_MODE:
      s.readerScrollMode = !s.readerScrollMode;
      return true;
    case ROW_BACKLIGHT_ON:
      s.backlightOn = !s.backlightOn;
      return true;
    case ROW_BACKLIGHT_BRIGHTNESS:
      s.backlightBrightness = nextBrightness(s.backlightBrightness);
      return true;
    case ROW_BATTERY_WARN:
      // Cycle 10% -> 20% -> 30% -> 10%.
      s.batteryWarnPercent = (s.batteryWarnPercent <= 10)   ? 20
                             : (s.batteryWarnPercent <= 20) ? 30
                                                            : 10;
      return true;
    case ROW_MORNING_FETCH:
      s.morningFetchEnabled = !s.morningFetchEnabled;
      return true;
    case ROW_NEWS_SUMMARY:
      s.newsShowSummary = !s.newsShowSummary;
      return true;
    case ROW_FLASHCARD_MODE:
      // Cycle FSRS (default) -> Shuffle -> In Order -> FSRS.
      s.flashcardMode = (s.flashcardMode == 2) ? 0 : (uint8_t)(s.flashcardMode + 1);
      return true;
    case ROW_FLASHCARD_GOAL:
      // Cycle 10 -> 20 -> 30 -> 50 -> 10 cards/day.
      s.flashcardDailyGoal = (s.flashcardDailyGoal <= 10)   ? 20
                             : (s.flashcardDailyGoal <= 20) ? 30
                             : (s.flashcardDailyGoal <= 30) ? 50
                                                            : 10;
      return true;
    case ROW_AMBIENT_DECK:
      // Deck choice lives in the Flashcards picker (it knows the
      // deck names); tapping here resets ambient to all decks.
      s.ambientDeck = "";
      return true;
    case ROW_CALENDAR_VIEW:
      s.calendarDefaultView = (uint8_t)((s.calendarDefaultView + 1) % 3);
      return true;
    case ROW_TIMER_FLASH:
      s.timerFlashOnDone = !s.timerFlashOnDone;
      return true;
    case ROW_READER_LINE_SPACING:
      s.readerLineSpacing = (uint8_t)((s.readerLineSpacing + 1) % 3);
      return true;
    case ROW_READER_MARGIN:
      s.readerMargin = (uint8_t)((s.readerMargin + 1) % 3);
      return true;
    case ROW_READER_JUSTIFY:
      s.readerJustify = !s.readerJustify;
      return true;
    case ROW_READER_THEME:
      s.readerTheme = (uint8_t)((s.readerTheme + 1) % 3);
      return true;
    case ROW_READER_PAGE_ANIM:
      s.readerPageAnim = (uint8_t)((s.readerPageAnim + 1) % 2);
      return true;
    case ROW_READING_GOAL:
      // Cycle 5 -> 10 -> 20 -> 30 -> 45 -> 60 -> 5 minutes/day.
      switch (s.readingGoalMin) {
        case 5: s.readingGoalMin = 10; break;
        case 10: s.readingGoalMin = 20; break;
        case 20: s.readingGoalMin = 30; break;
        case 30: s.readingGoalMin = 45; break;
        case 45: s.readingGoalMin = 60; break;
        case 60: s.readingGoalMin = 5; break;
        default: s.readingGoalMin = 20; break;
      }
      return true;
    case ROW_LIBRARY_VIEW:
      s.libraryCoverView = !s.libraryCoverView;
      return true;
    case ROW_LIBRARY_SORT:
      s.librarySort = (uint8_t)((s.librarySort + 1) % 3);
      return true;
    case ROW_LIBRARY_FILTER:
      s.libraryFilter = (uint8_t)((s.libraryFilter + 1) % 4);
      return true;
    case ROW_READER_DYSLEXIA:
      applyReaderDyslexiaPreset(s, !s.readerDyslexiaPreset);
      return true;
    case ROW_READER_RULER:
      s.readerRuler = !s.readerRuler;
      return true;
    case ROW_READER_FONT:
      s.readerFontFamily = (uint8_t)((s.readerFontFamily + 1) % 3);
      return true;
    case ROW_UPLOAD_BOOKS:
    case ROW_BACKUP_RESTORE:
    case ROW_SOFTWARE_UPDATE:
      return false;  // action rows: settingsTap reports 2 / 3
    default:
      return false;
  }
}

struct RowRect {
  int16_t x, y, w, h;
  uint8_t row;  // SettingRow id
};

void drawSettingRow(int16_t x, int16_t y, int16_t w, uint8_t row, const Settings &s) {
  text(x, y + 8, settingRowLabel(row), 2);
  String v = settingRowValue(row, s);
  int16_t vw = (int16_t)v.length() * charWidth(2);
  text(x + w - vw, y + 8, v, 2, true);
  hline(x, y + 44, w);
}

// Rows relevant to one app, for perAppSettingsDraw/Tap.
uint8_t perAppRows(const String &appName, uint8_t *out, uint8_t maxOut) {
  uint8_t n = 0;
  auto add = [&](uint8_t r) {
    if (n < maxOut) out[n++] = r;
  };
  if (appName.equalsIgnoreCase("Reader")) {
    add(ROW_FONT_SIZE);
    add(ROW_READER_FONT);
    add(ROW_READER_MODE);
    add(ROW_READER_LINE_SPACING);
    add(ROW_READER_MARGIN);
    add(ROW_READER_JUSTIFY);
    add(ROW_READER_THEME);
    add(ROW_READER_PAGE_ANIM);
    add(ROW_READING_GOAL);
    add(ROW_LIBRARY_VIEW);
    add(ROW_LIBRARY_SORT);
    add(ROW_LIBRARY_FILTER);
    add(ROW_READER_DYSLEXIA);
    add(ROW_READER_RULER);
    add(ROW_UPLOAD_BOOKS);
    add(ROW_BACKUP_RESTORE);
  } else if (appName.equalsIgnoreCase("Timer")) {
    add(ROW_TIMER_FLASH);
  } else if (appName.equalsIgnoreCase("News")) {
    add(ROW_NEWS_SUMMARY);
  } else if (appName.equalsIgnoreCase("Flashcards")) {
    add(ROW_FLASHCARD_MODE);
    add(ROW_FLASHCARD_GOAL);
    add(ROW_AMBIENT_DECK);
  } else if (appName.equalsIgnoreCase("Calendar")) {
    add(ROW_CALENDAR_VIEW);
  }
  return n;
}

// ---------------------------------------------------------------- weather

int celsiusToF(int c) { return (c * 9) / 5 + 32; }

String formatUpdatedAt(const String &iso) {
  if (iso.length() == 0) return "";
  DateParts p;
  if (!parseIso(iso, p)) return iso;
  return shortDate(p) + " " + time12h(p.hour, p.minute);
}

// ---------------------------------------------------------------- capture keyboard

enum KeyKind : uint8_t { KEY_LETTER, KEY_SPACE, KEY_BACK, KEY_DONE };

struct KeyRect {
  int16_t x, y, w, h;
  char ch;  // letter (lowercase), ' ' for space
  uint8_t kind;  // KeyKind
};

static const char *const KEY_ROWS[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};

static KeyRect g_keys[32];
static uint8_t g_keyCount = 0;
static String g_currentText;
static bool g_justSaved = false;

void buildKeyboard() {
  g_keyCount = 0;
  const int16_t margin = 12;
  const int16_t gap = 6;
  const int16_t keyH = 52;
  const int16_t rowY[3] = {176, 234, 292};
  for (uint8_t r = 0; r < 3; r++) {
    String row = KEY_ROWS[r];
    int n = row.length();
    int16_t keyW = (int16_t)((W - 2 * margin - (n - 1) * gap) / n);
    for (int i = 0; i < n && g_keyCount < 32; i++) {
      g_keys[g_keyCount++] = { (int16_t)(margin + i * (keyW + gap)), rowY[r],
                               keyW, keyH, row[i], KEY_LETTER };
    }
  }
  // Bottom row: Space (wide) | Backspace | Done.
  const int16_t by = 350;
  if (g_keyCount + 3 <= 32) {
    g_keys[g_keyCount++] = {margin, by, 260, keyH, ' ', KEY_SPACE};
    g_keys[g_keyCount++] = {margin + 266, by, 118, keyH, '\0', KEY_BACK};
    g_keys[g_keyCount++] = {margin + 390, by, 126, keyH, '\0', KEY_DONE};
  }
}

// ---------------------------------------------------------------- settings hit lists

static RowRect g_settingsRows[ROW_COUNT];
static uint8_t g_settingsRowCount = 0;

static RowRect g_perAppRows[MAX_PER_APP_ROWS];
static uint8_t g_perAppRowCount = 0;

// ---------------------------------------------------------------- control center hit list

struct CcRect {
  int16_t x, y, w, h;
  uint8_t id;  // 0 WiFi, 1 backlight toggle, 2 brightness, 3 Refresh
};

static CcRect g_ccRects[4];
static uint8_t g_ccRectCount = 0;

}  // namespace

// =====================================================================
// Weather
// =====================================================================

WeatherData parseWeatherJson(const String &json) {
  WeatherData w;
  w.location = "Rexburg, ID";  // default; overwritten if the JSON says so
  if (json.length() == 0) {
    w.location = "";
    return w;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    Serial.print("parseWeatherJson: JSON parse failed: ");
    Serial.println(err.c_str());
    w.location = "";
    return w;
  }
  // The hosted file carries a "weather" object; a bare weather
  // object (one that actually carries weather fields) is also
  // accepted. A file with no weather data at all returns empty.
  JsonObject obj = doc["weather"];
  if (obj.isNull()) {
    if (doc["temp_c"].isNull() && doc["condition"].isNull() &&
        doc["high_c"].isNull() && doc["forecast"].isNull()) {
      w.location = "";
      return w;
    }
    obj = doc.as<JsonObject>();
  }

  String loc = obj["location"] | "";
  if (loc.length() > 0) w.location = loc;
  w.condition = obj["condition"] | "";
  w.tempC = obj["temp_c"] | 0;
  w.highC = obj["high_c"] | 0;
  w.lowC = obj["low_c"] | 0;
  w.humidity = obj["humidity"] | 0;
  w.windKph = obj["wind_kph"] | 0;
  w.updatedAt = obj["updated_at"] | "";

  // Forecast: up to 5 days.
  w.forecast.clear();
  for (JsonObject f : obj["forecast"].as<JsonArray>()) {
    if (w.forecast.size() >= 5) break;
    ForecastDay d;
    d.day = f["day"] | "";
    d.condition = f["condition"] | "";
    d.highC = f["high_c"] | 0;
    d.lowC = f["low_c"] | 0;
    w.forecast.push_back(d);
  }
  return w;
}

void weatherDraw(const WeatherData &w, const String &timeStr,
                 uint8_t batteryPct, bool wifiConnected) {
  static uint8_t redraws = 0;
  clear();
  statusBar(timeStr, batteryPct, wifiConnected);
  header("Weather");

  bool empty = (w.location.length() == 0 && w.condition.length() == 0);
  if (empty) {
    textCentered(0, 300, W, "No weather yet", 3, true);
    textWrapped(60, 360, W - 120,
                "Weather updates with the morning fetch.", 2);
    footerHint("Tap Refresh on the home screen to fetch now.");
    refresh(fullRefreshDue(redraws));
    return;
  }

  // Location + big temperature.
  textCentered(0, CONTENT_Y + 56, W, w.location, 2, true);
  String temp = String(w.tempC) + "C  (" + String(celsiusToF(w.tempC)) + "F)";
  textCentered(0, CONTENT_Y + 92, W, temp, 3, true);
  if (w.condition.length() > 0)
    textCentered(0, CONTENT_Y + 140, W, w.condition, 2);

  // High / low / humidity / wind.
  int16_t y = CONTENT_Y + 196;
  text(24, y, "High  " + String(w.highC) + "C (" + String(celsiusToF(w.highC)) + "F)", 2);
  text(280, y, "Low  " + String(w.lowC) + "C (" + String(celsiusToF(w.lowC)) + "F)", 2);
  y += 40;
  text(24, y, "Humidity  " + String(w.humidity) + "%", 2);
  text(280, y, "Wind  " + String(w.windKph) + " kph", 2);
  y += 40;
  String upd = formatUpdatedAt(w.updatedAt);
  if (upd.length() > 0) text(24, y, "Updated " + upd, 1);

  // 5-day forecast row.
  y += 64;
  text(24, y, "5-day forecast", 2, true);
  y += 36;
  const int16_t colW = 96;
  const int16_t colGap = 6;
  for (size_t i = 0; i < w.forecast.size() && i < 5; i++) {
    int16_t cx = (int16_t)(24 + i * (colW + colGap));
    const ForecastDay &d = w.forecast[i];
    rect(cx, y, colW, 108, false);
    textCentered(cx, y + 8, colW, d.day, 2, true);
    String cond = d.condition;
    if (cond.length() > 9) cond = cond.substring(0, 9);
    textCentered(cx, y + 38, colW, cond, 1);
    textCentered(cx, y + 66, colW,
                 String(d.highC) + " / " + String(d.lowC) + "C", 1);
  }
  if (w.forecast.size() == 0)
    text(24, y, "No forecast yet.", 1);

  footerHint("Rexburg, ID — updates with the morning fetch.");
  refresh(fullRefreshDue(redraws));
}

// =====================================================================
// Capture
// =====================================================================

void captureDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  static uint8_t redraws = 0;
  buildKeyboard();
  clear();
  statusBar(timeStr, batteryPct, wifiConnected);
  header("Capture");

  // Note being typed, at the top.
  int16_t noteY = CONTENT_Y + 52;
  rect(12, noteY, W - 24, 72, false);
  if (g_currentText.length() > 0) {
    textWrapped(24, noteY + 10, W - 48, g_currentText, 2);
  } else {
    text(24, noteY + 10, "Type a note...", 2);
  }
  if (g_justSaved) {
    textCentered(0, noteY + 78, W, "Saved - syncs to Notion later", 2, true);
  }

  // On-screen QWERTY keyboard: 3 letter rows + Space / Back / Done.
  for (uint8_t i = 0; i < g_keyCount; i++) {
    const KeyRect &k = g_keys[i];
    String label;
    if (k.kind == KEY_SPACE) {
      label = "Space";
    } else if (k.kind == KEY_BACK) {
      label = "Bksp";
    } else if (k.kind == KEY_DONE) {
      label = "Done";
    } else {
      char upper[2] = {(char)(k.ch - 'a' + 'A'), '\0'};
      label = upper;
    }
    button(k.x, k.y, k.w, k.h, label);
  }

  // Queued unsynced notes below.
  int16_t y = 424;
  std::vector<CaptureNote> queued = Store::loadCaptures();
  uint8_t unsynced = 0;
  for (size_t i = 0; i < queued.size(); i++)
    if (!queued[i].synced) unsynced++;
  text(12, y, "Queued (" + String(unsynced) + ")", 2, true);
  y += 32;
  uint8_t shown = 0;
  for (size_t i = 0; i < queued.size() && shown < 4; i++) {
    if (queued[i].synced) continue;
    DateParts p;
    String when = "";
    if (parseIso(queued[i].createdIso, p)) when = shortDate(p) + " ";
    int lines = textWrapped(12, y, W - 24, when + queued[i].text, 1, 20);
    y += (int16_t)(lines * 20 + 8);
    hline(12, y - 4, W - 24);
    shown++;
  }
  if (unsynced == 0) text(12, y, "No queued notes.", 1);

  footerHint("Tap keys to type. Done saves the note.");
  refresh(fullRefreshDue(redraws));
}

bool captureTap(int16_t x, int16_t y, const String &createdIso) {
  if (g_keyCount == 0) buildKeyboard();
  for (uint8_t i = 0; i < g_keyCount; i++) {
    const KeyRect &k = g_keys[i];
    if (!inRect(x, y, k.x, k.y, k.w, k.h)) continue;
    switch (k.kind) {
      case KEY_LETTER:
        if (g_currentText.length() < 140) g_currentText += k.ch;
        g_justSaved = false;
        return false;
      case KEY_SPACE:
        if (g_currentText.length() < 140) g_currentText += ' ';
        g_justSaved = false;
        return false;
      case KEY_BACK:
        if (g_currentText.length() > 0)
          g_currentText.remove(g_currentText.length() - 1);
        g_justSaved = false;
        return false;
      case KEY_DONE: {
        if (g_currentText.length() == 0) return false;
        CaptureNote note;
        note.text = g_currentText;
        note.createdIso = createdIso;
        note.synced = false;
        if (!Store::queueCapture(note)) {
          Serial.println("captureTap: queueCapture failed");
          return false;
        }
        g_currentText = "";
        g_justSaved = true;
        return true;
      }
      default:
        return false;
    }
  }
  return false;
}

String captureCurrentText() { return g_currentText; }

// =====================================================================
// Settings
// =====================================================================

void settingsDraw(Settings &s, const String &timeStr,
                  uint8_t batteryPct, bool wifiConnected) {
  static uint8_t redraws = 0;
  clear();
  statusBar(timeStr, batteryPct, wifiConnected);
  header("Settings");

  // General Settings fit: the Reader appearance/library rows
  // are intentionally skipped here -- they live in per-app
  // Reader settings (font size, reader mode, Upload books and
  // Backup / restore stay below). These 15 rows at 52px from
  // y=92 end at 872, clear of the footer and nav bar (916).
  // g_settingsRows is still sized [ROW_COUNT], so the guard
  // below stays correct however many rows are listed here.
  static const uint8_t generalRows[] = {
      ROW_FONT_SIZE,   ROW_READER_MODE, ROW_BACKLIGHT_ON,
      ROW_BACKLIGHT_BRIGHTNESS, ROW_BATTERY_WARN, ROW_MORNING_FETCH,
      ROW_NEWS_SUMMARY, ROW_FLASHCARD_MODE, ROW_FLASHCARD_GOAL,
      ROW_AMBIENT_DECK, ROW_CALENDAR_VIEW, ROW_TIMER_FLASH,
      ROW_UPLOAD_BOOKS, ROW_BACKUP_RESTORE, ROW_SOFTWARE_UPDATE,
  };
  int16_t y = CONTENT_Y + 56;
  const int16_t rowH = 52;  // 15 rows end at 872, clear of footer
  g_settingsRowCount = 0;
  for (uint8_t i = 0; i < sizeof(generalRows) / sizeof(generalRows[0]); i++) {
    uint8_t r = generalRows[i];
    drawSettingRow(12, y, W - 24, r, s);
    if (g_settingsRowCount < ROW_COUNT)
      g_settingsRows[g_settingsRowCount++] = {12, y, W - 24, rowH, r};
    y += rowH;
  }

  footerHint("Tap a row to change it.");
  refresh(fullRefreshDue(redraws));
}

int settingsTap(int16_t x, int16_t y, Settings &s) {
  for (uint8_t i = 0; i < g_settingsRowCount; i++) {
    const RowRect &r = g_settingsRows[i];
    if (!inRect(x, y, r.x, r.y, r.w, r.h)) continue;
    if (r.row == ROW_UPLOAD_BOOKS || r.row == ROW_BACKUP_RESTORE)
      return 2;  // caller opens upload page (books + backup/restore)
    if (r.row == ROW_SOFTWARE_UPDATE) return 3;  // caller opens OTA
    if (!applySettingRow(r.row, s)) return 0;
    Store::saveSettings(s);
    return 1;
  }
  return 0;
}

// =====================================================================
// Per-app settings
// =====================================================================

void perAppSettingsDraw(const String &appName, Settings &s) {
  // Draws only the rows relevant to one app, starting below the
  // status bar. Callers that embed this in their own screen draw
  // their own header/status bar first; this adds a section title.
  uint8_t rows[MAX_PER_APP_ROWS];
  uint8_t n = perAppRows(appName, rows, MAX_PER_APP_ROWS);
  text(12, CONTENT_Y + 8, appName + " Settings", 3, true);
  hline(12, CONTENT_Y + 44, W - 24);
  g_perAppRowCount = 0;
  if (n == 0) {
    text(12, CONTENT_Y + 64, "No settings for this app.", 2);
    return;
  }
  int16_t y = CONTENT_Y + 56;  // 92 on the 540x960 panel
  // 16 Reader rows: shrink row height so they end above the
  // nav bar at 916 (16 x 50 = 800, 92 + 800 = 892).
  const int16_t rowH = n > 14 ? 50 : 54;
  for (uint8_t i = 0; i < n; i++) {
    drawSettingRow(12, y, W - 24, rows[i], s);
    if (g_perAppRowCount < MAX_PER_APP_ROWS)
      g_perAppRows[g_perAppRowCount++] = {12, y, W - 24, rowH, rows[i]};
    y += rowH;
  }
}

int perAppSettingsTap(int16_t x, int16_t y, const String &appName, Settings &s) {
  (void)appName;  // rows were recorded by perAppSettingsDraw
  for (uint8_t i = 0; i < g_perAppRowCount; i++) {
    const RowRect &r = g_perAppRows[i];
    if (!inRect(x, y, r.x, r.y, r.w, r.h)) continue;
    if (r.row == ROW_UPLOAD_BOOKS || r.row == ROW_BACKUP_RESTORE)
      return 2;  // caller opens upload page (books + backup/restore)
    if (!applySettingRow(r.row, s)) return 0;
    Store::saveSettings(s);
    return 1;
  }
  return 0;
}

// =====================================================================
// Control Center
// =====================================================================

void controlCenterDraw(bool wifiConnected, const String &ssid,
                       uint8_t batteryPct, Settings &s) {
  static uint8_t redraws = 0;
  // Panel: top-right drag-down sheet. No statusBar call — the
  // caller already drew the screen underneath.
  const int16_t px = 24, py = STATUS_BAR_H + 8, pw = W - 48, ph = 380;
  rect(px, py, pw, ph, false);
  text(px + 16, py + 14, "Control Center", 3, true);
  hline(px + 16, py + 52, pw - 32);

  int16_t y = py + 68;
  const int16_t rowH = 56;
  g_ccRectCount = 0;

  // WiFi toggle + current SSID.
  text(px + 16, y + 8, "WiFi", 2);
  String wifiVal = wifiConnected
                       ? (ssid.length() > 0 ? ssid : "Connected")
                       : "Off";
  int16_t vw = (int16_t)wifiVal.length() * charWidth(2);
  text(px + pw - 16 - vw, y + 8, wifiVal, 2, true);
  g_ccRects[g_ccRectCount++] = {(int16_t)(px + 16), y, (int16_t)(pw - 32), rowH, 0};
  y += rowH;
  hline(px + 16, y - 8, pw - 32);

  // Backlight toggle.
  text(px + 16, y + 8, "Backlight", 2);
  String bl = onOff(s.backlightOn);
  vw = (int16_t)bl.length() * charWidth(2);
  text(px + pw - 16 - vw, y + 8, bl, 2, true);
  g_ccRects[g_ccRectCount++] = {(int16_t)(px + 16), y, (int16_t)(pw - 32), rowH, 1};
  y += rowH;
  hline(px + 16, y - 8, pw - 32);

  // Brightness (tap to cycle Low / Med / High).
  text(px + 16, y + 8, "Brightness", 2);
  String br = brightnessLabel(s.backlightBrightness);
  vw = (int16_t)br.length() * charWidth(2);
  text(px + pw - 16 - vw, y + 8, br, 2, true);
  g_ccRects[g_ccRectCount++] = {(int16_t)(px + 16), y, (int16_t)(pw - 32), rowH, 2};
  y += rowH;
  hline(px + 16, y - 8, pw - 32);

  // Battery % with bar.
  text(px + 16, y + 8, "Battery  " + String(batteryPct) + "%", 2, true);
  progressBar(px + 16, y + 36, pw - 32, 12, batteryPct / 100.0f);
  y += rowH + 8;

  // Refresh button (opens the Update picker — signalled via the
  // refreshPressed out-param of controlCenterTap).
  button(px + 16, y, pw - 32, 48, "Refresh");
  g_ccRects[g_ccRectCount++] = {(int16_t)(px + 16), y, (int16_t)(pw - 32), 48, 3};

  refresh(fullRefreshDue(redraws));
}

bool controlCenterTap(int16_t x, int16_t y, Settings &s,
                      bool &refreshPressed, bool &wifiTogglePressed) {
  refreshPressed = false;
  wifiTogglePressed = false;
  for (uint8_t i = 0; i < g_ccRectCount; i++) {
    const CcRect &r = g_ccRects[i];
    if (!inRect(x, y, r.x, r.y, r.w, r.h)) continue;
    switch (r.id) {
      case 0:  // WiFi toggle — caller owns connect/disconnect.
        wifiTogglePressed = true;
        return true;
      case 1:  // Backlight on/off.
        s.backlightOn = !s.backlightOn;
        Store::saveSettings(s);
        return true;
      case 2:  // Brightness cycle.
        s.backlightBrightness = nextBrightness(s.backlightBrightness);
        Store::saveSettings(s);
        return true;
      case 3:  // Refresh — caller opens the Update picker.
        refreshPressed = true;
        return true;
      default:
        return false;
    }
  }
  return false;
}

}  // namespace eink
