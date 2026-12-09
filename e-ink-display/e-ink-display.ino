/*
 * e-ink-display.ino — starter firmware
 * LILYGO T5 E-Paper S3 Pro Lite, ESP32-S3, 4.7" ED047TC1 540x960
 *
 * STARTER skeleton, not finished firmware. Core plumbing is real;
 * most app screens are TODO stubs — see README.md and docs/DESIGN.md.
 *
 * Locked design (Dec 8, 2026):
 *  - Arduino framework, LilyGo-EPD47 / GxEPD2 style
 *  - Data: hosted JSON page, morning fetch + tap Refresh (checkbox picker)
 *  - WiFi: hotspot setup on phone, remembers Las Vegas + Rexburg
 *  - Power: off to Isaiah+Shelby photo + time/date, NO auto timeout
 *  - Home circle (capacitive): Home. io21: warm backlight on/off.
 *  - Reader: tap right/left, swipe, Settings font size, endless Scroll mode
 *  - Timer: general, presets 5/15/25/45 + custom, flash 1s + "Timer Done"
 */

#include <Arduino.h>
#include <GxEPD2_BW.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <Button2.h>

#include "../src/config.h"
#include "../src/data.h"

// ---------------------------------------------------------------- display
// GxEPD2 display driver for the ED047TC1 panel. The exact driver class
// and pin wiring come from the LilyGo-EPD47 library / Lite pinmap —
// check the Lite wiki before flashing; the constructor below follows
// the LilyGo-EPD47 examples for the T5-4.7-S3 series.
// TODO: verify the driver class / pins against the Lite pinmap on first
// bring-up; the basic T5 board's wiring is not assumed here.
// GxEPD2_BW<GxEPD2_470_GDEY047T81, GxEPD2_470_GDEY047T81::HEIGHT> display(
//     GxEPD2_470_GDEY047T81(/*CS=*/5, /*DC=*/17, /*RST=*/16, /*BUSY=*/4));
//
// The display object is intentionally left to the first bring-up step
// so a wrong pin guess is not baked in. All drawing in this file goes
// through draw*() helpers that call display.* — wire `display` up in
// setupDisplay() once the Lite pinmap is confirmed.

WiFiMulti wifiMulti;
Button2 backlightButton(PIN_BUTTON_IO21);

// ---------------------------------------------------------------- state
enum class Screen {
  HOME,
  DIGEST,
  CALENDAR,
  HOMEWORK,
  READER,
  READING,   // inside a book
  TIMER,
  SPOTIFY,   // TODO
  NEWS,
  GAMES,     // TODO
  FLASHCARDS,
  HABITS,
  WEATHER,   // TODO
  CAPTURE,   // TODO
  SETTINGS,
  UPDATE_PICKER,  // Refresh checkbox picker
  CONTROL_CENTER,
  SLEEP_PHOTO,
};

static Screen currentScreen = Screen::HOME;
static Screen previousScreen = Screen::HOME;

static eink::HostedData hosted;
static bool hasData = false;

// Reader state
static int currentBookIndex = -1;
static int currentPage = 0;
static int totalPages = 0;
static bool readerScrollMode = false;  // false = page mode, true = endless scroll
static int readerScrollOffsetLines = 0;
static uint8_t readerFontSize = 2;     // 1 = small, 2 = medium, 3 = large (Settings)
static uint8_t pageTurnsSinceFullRefresh = 0;

// Timer state
static bool timerRunning = false;
static uint32_t timerEndsAtMs = 0;
static uint32_t timerTotalMs = 0;

// Backlight
static bool backlightOn = false;

// Battery (read from BQ27220 fuel gauge in real code — stub value here)
static uint8_t batteryPercent = 100;
static bool batteryWarned = false;

// ---------------------------------------------------------------- forward decls
void setupDisplay();
void drawHome();
void drawStatusBar();
void drawDigest();
void drawCalendar();
void drawHomework();
void drawReader();
void drawReading();
void drawTimer();
void drawNews();
void drawFlashcards();
void drawHabits();
void drawSettings();
void drawUpdatePicker();
void drawControlCenter();
void drawSleepPhoto();
void drawScreen(Screen s);
void goHome();
void sleepToPhoto();
void toggleBacklight();
void doFullRefreshIfDue();
bool connectWiFi();
void startHotspotSetup();  // TODO: real captive-portal setup page
void morningFetch();
void refreshSelected(const std::vector<String> &sections);
void onTouch(int16_t x, int16_t y);
void onSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2);
void checkTimerDone();
void warnBatteryIfLow();

// ---------------------------------------------------------------- setup / loop
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\nE-ink Display — starter firmware");
  Serial.println("LILYGO T5 E-Paper S3 Pro Lite, ESP32-S3, 540x960");

  setupDisplay();

  // Backlight button: io21, tap = warm backlight on/off.
  backlightButton.setTapHandler([](Button2 &b) { toggleBacklight(); });
  // TODO: wire the capacitive Home circle via the GT911 touch code
  // (home_button_pressed() / touchpad btn_state in the LilyGo BSP).
  // TODO: wire GT911 touch -> onTouch() / onSwipe().

  // WiFi: remember Las Vegas home + Rexburg apartment.
  if (strlen(WIFI_SSID_HOME) > 0) {
    wifiMulti.addAP(WIFI_SSID_HOME, WIFI_PASS_HOME);
  }
  if (strlen(WIFI_SSID_REXBURG) > 0) {
    wifiMulti.addAP(WIFI_SSID_REXBURG, WIFI_PASS_REXBURG);
  }

  if (!connectWiFi()) {
    // No saved WiFi, or none in range: hotspot setup on the phone.
    startHotspotSetup();
  } else {
    morningFetch();
  }

  drawScreen(Screen::HOME);
}

void loop() {
  backlightButton.loop();
  // TODO: poll GT911 touch here and call onTouch() / onSwipe().
  // TODO: poll power button -> sleepToPhoto().
  // TODO: RTC wake for the morning fetch (PCF8563).
  checkTimerDone();
  warnBatteryIfLow();
  delay(50);
}

// ---------------------------------------------------------------- display
void setupDisplay() {
  // TODO: init the real display object (see the commented constructor
  // at the top of this file) once the Lite pinmap is confirmed, e.g.:
  //   display.init(115200, true, 2, false);
  //   display.setRotation(0);  // portrait 540x960
  //   display.setTextColor(GxEPD_BLACK);
  Serial.println("setupDisplay: TODO — wire display object to Lite pinmap");
}

void doFullRefreshIfDue() {
  // Partial refresh for a long time leaves ghosting / damage.
  // Full refresh every few page turns.
  pageTurnsSinceFullRefresh++;
  if (pageTurnsSinceFullRefresh >= FULL_REFRESH_EVERY_N_TURNS) {
    pageTurnsSinceFullRefresh = 0;
    // TODO: display.display(true);  // full refresh
    Serial.println("full refresh");
  }
}

// ---------------------------------------------------------------- screens
void drawStatusBar() {
  // iPhone-style status bar on top: time (left), battery + WiFi (right).
  // TODO: draw with display.* — time from RTC (PCF8563, synced by WiFi),
  // battery % from the fuel gauge, WiFi icon when connected.
  Serial.println("drawStatusBar: time | battery | WiFi (TODO: real draw)");
}

void drawHome() {
  // Tiles only, in the locked order:
  // Digest, Calendar, Homework, Reader, Timer, Spotify, News, Games,
  // Flashcards, Habits, Weather, Capture, Settings.
  // 2 big columns. No next-class / next-homework preview.
  // TODO: draw tiles with display.* — each tile is a touch target that
  // opens its screen (see onTouch()).
  drawStatusBar();
  Serial.println("drawHome: tiles (TODO: real draw)");
}

void drawDigest() {
  // Morning Digest order: Classes, then Homework, then News.
  // TODO: draw from hosted.digest.
  drawStatusBar();
  Serial.println("drawDigest: TODO");
}

void drawCalendar() {
  // Google Calendar look: Day / Week / Month, time blocks sized by
  // real start/end, classes solid black, work hatched, other outlined,
  // NOW line on today. Tap an event = before-class recap.
  // TODO: draw from hosted.calendar.
  drawStatusBar();
  Serial.println("drawCalendar: TODO");
}

void drawHomework() {
  // By due date (earliest first), replaces the Homework Tracker.
  // TODO: draw from hosted.homework (already sorted in data.cpp).
  drawStatusBar();
  Serial.println("drawHomework: TODO");
}

void drawReader() {
  // Book list — books on the SD card in /books/, plus hosted books
  // to download over WiFi (see README.md).
  // TODO: list SD books, download hosted books on tap.
  drawStatusBar();
  Serial.println("drawReader: TODO");
}

void drawReading() {
  // Inside a book.
  // Page mode: tap right = next, tap left = back, swipe works.
  // Scroll mode (endless): tap/swipe up/down moves a couple of lines.
  // Bottom: page % + time left. Font size from Settings.
  // TODO: real EPUB/TXT rendering from the SD card.
  drawStatusBar();
  Serial.print("drawReading: page ");
  Serial.print(currentPage);
  Serial.print(" / ");
  Serial.print(totalPages);
  Serial.print(readerScrollMode ? " scroll mode" : " page mode");
  Serial.println(" (TODO: real render)");
}

void drawTimer() {
  // General timer: presets 5/15/25/45 + custom minutes.
  // On done: screen flashes 1 second and displays "Timer Done".
  drawStatusBar();
  Serial.println("drawTimer: TODO");
}

void drawNews() {
  // Ground News Last 24: headlines + 1-line summary.
  // Tap a headline to mark ★ PHONE (read further on phone).
  // TODO: draw from hosted.news; tapping toggles NewsItem.phone and
  // syncs the mark back on the next fetch.
  drawStatusBar();
  Serial.println("drawNews: TODO");
}

void drawFlashcards() {
  // Decks from Notion, per class. Shuffle and In Order options.
  // Tap to flip, Got it drops a card, Still learning recycles it.
  // TODO: draw from hosted.flashcards.
  drawStatusBar();
  Serial.println("drawFlashcards: TODO");
}

void drawHabits() {
  // Habits: Scripture, Workout, Run, Read.
  // Today checklist + Mon-Sun week grid + streaks.
  // TODO: draw + persist checks (SD card / hosted sync).
  drawStatusBar();
  Serial.println("drawHabits: TODO");
}

void drawSettings() {
  // General Settings app + per-app settings (in each app's own ⚙).
  // Lots of easy custom options: font size, backlight, refresh,
  // reading mode, timer presets, home order — all just taps.
  drawStatusBar();
  Serial.println("drawSettings: TODO");
}

void drawUpdatePicker() {
  // Refresh checkbox picker: Digest, Calendar, Homework, News,
  // Flashcards, Reader — each with last-updated time. Tick what you
  // want, hit Update, fetch just those. Select all / Clear.
  // TODO: draw checkboxes + Update button; on Update call
  // refreshSelected() with the checked sections.
  drawStatusBar();
  Serial.println("drawUpdatePicker: TODO");
}

void drawControlCenter() {
  // Drag down from top right: WiFi, backlight, Refresh, battery.
  // TODO: draw toggles; drag-down gesture detected in onSwipe().
  drawStatusBar();
  Serial.println("drawControlCenter: TODO");
}

void drawSleepPhoto() {
  // Off / picture frame: Isaiah + Shelby snow photo, full-bleed
  // 540x960, 16 grey, with time/date on top. Tap / Power wakes.
  // The photo file is data/sleep-photo.jpg — add it locally, it is
  // not in this repo. TODO: load from SD card and draw it.
  Serial.println("drawSleepPhoto: TODO — load sleep-photo.jpg from SD");
}

void drawScreen(Screen s) {
  previousScreen = currentScreen;
  currentScreen = s;
  switch (s) {
    case Screen::HOME:           drawHome(); break;
    case Screen::DIGEST:         drawDigest(); break;
    case Screen::CALENDAR:       drawCalendar(); break;
    case Screen::HOMEWORK:       drawHomework(); break;
    case Screen::READER:         drawReader(); break;
    case Screen::READING:        drawReading(); break;
    case Screen::TIMER:          drawTimer(); break;
    case Screen::SPOTIFY:
      // TODO: Spotify remote — Now Playing + queue, no playlists.
      // Needs Spotify auth / hosted relay; phone still plays music.
      Serial.println("Spotify: TODO");
      break;
    case Screen::NEWS:           drawNews(); break;
    case Screen::GAMES:
      // TODO: 9 games — Chess, Sudoku, Solitaire, Minesweeper, 2048,
      // Blackjack, Trail West, Pixel Pet, Poker. Save progress when
      // leaving a game. None implemented in this starter.
      Serial.println("Games: TODO");
      break;
    case Screen::FLASHCARDS:     drawFlashcards(); break;
    case Screen::HABITS:         drawHabits(); break;
    case Screen::WEATHER:
      // TODO: separate Weather app.
      Serial.println("Weather: TODO");
      break;
    case Screen::CAPTURE:
      // TODO: type a short note on the on-screen keyboard, sync to
      // Notion later.
      Serial.println("Capture: TODO");
      break;
    case Screen::SETTINGS:       drawSettings(); break;
    case Screen::UPDATE_PICKER:  drawUpdatePicker(); break;
    case Screen::CONTROL_CENTER: drawControlCenter(); break;
    case Screen::SLEEP_PHOTO:    drawSleepPhoto(); break;
  }
}

void goHome() { drawScreen(Screen::HOME); }

// ---------------------------------------------------------------- power / sleep
void sleepToPhoto() {
  // Power button: sleep to the photo + time/date picture frame.
  // NO auto timeout — this is only called from the power button.
  // E-ink holds the last image with no power, so a book page (or any
  // screen) stays visible until the power button is pressed.
  drawScreen(Screen::SLEEP_PHOTO);
  // TODO: deep sleep (esp_deep_sleep_start), wake on power button /
  // touch. Keep the photo on screen while asleep.
  Serial.println("sleepToPhoto: TODO — deep sleep, wake on power/touch");
}

// ---------------------------------------------------------------- backlight
void toggleBacklight() {
  backlightOn = !backlightOn;
  // TODO: analogWrite / LEDC on PIN_BACKLIGHT_EN, warm front light.
  Serial.print("backlight ");
  Serial.println(backlightOn ? "on" : "off");
}

// ---------------------------------------------------------------- WiFi
bool connectWiFi() {
  Serial.println("connectWiFi: trying saved networks (Las Vegas + Rexburg)…");
  uint8_t status = wifiMulti.run();
  if (status == WL_CONNECTED) {
    Serial.print("WiFi connected: ");
    Serial.println(WiFi.SSID());
    return true;
  }
  Serial.println("connectWiFi: no saved network in range");
  return false;
}

void startHotspotSetup() {
  // TODO: real captive-portal setup page.
  // First boot with no saved WiFi: device starts AP "EINK-SETUP",
  // user joins it on their phone, enters home WiFi (+ Rexburg),
  // device saves both and restarts.
  Serial.println("startHotspotSetup: TODO — AP EINK-SETUP + setup page");
  WiFi.softAP(SETUP_AP_SSID, SETUP_AP_PASS);
}

// ---------------------------------------------------------------- data fetch
void morningFetch() {
  Serial.println("morningFetch: fetching hosted JSON…");
  eink::HostedData fresh;
  if (eink::fetchHostedData(fresh)) {
    hosted = fresh;
    hasData = true;
    Serial.println("morningFetch: ok");
  } else {
    Serial.println("morningFetch: failed — keeping last data");
  }
}

void refreshSelected(const std::vector<String> &sections) {
  Serial.println("refreshSelected: fetching checked sections…");
  if (eink::fetchSelected(sections, hosted)) {
    hasData = true;
    Serial.println("refreshSelected: ok");
  } else {
    Serial.println("refreshSelected: failed — keeping last data");
  }
}

// ---------------------------------------------------------------- touch
void onTouch(int16_t x, int16_t y) {
  // Capacitive Home circle: tap it = Home (any screen).
  // (Home circle is below the panel; y is in panel coordinates in the
  // real touch code — check the GT911 / BSP home-button reporting.)
  // TODO: check home_button_pressed() first, then handle the tap.

  if (currentScreen == Screen::SLEEP_PHOTO) {
    // Tap to wake from the photo.
    goHome();
    return;
  }

  if (currentScreen == Screen::READING) {
    // Tap right = next, tap left = back. In scroll mode, tap up/down
    // moves a couple of lines instead of a full page.
    if (readerScrollMode) {
      if (y < DISPLAY_HEIGHT / 2) readerScrollOffsetLines -= 2;
      else readerScrollOffsetLines += 2;
      if (readerScrollOffsetLines < 0) readerScrollOffsetLines = 0;
    } else {
      if (x >= DISPLAY_WIDTH / 2) {
        if (currentPage < totalPages - 1) currentPage++;
      } else {
        if (currentPage > 0) currentPage--;
      }
      doFullRefreshIfDue();
    }
    drawReading();
    return;
  }

  // TODO: home tile hit-testing, calendar event tap = before-class
  // recap, news tap = ★ PHONE toggle, etc.
  Serial.print("onTouch: ");
  Serial.print(x);
  Serial.print(", ");
  Serial.println(y);
}

void onSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
  // Drag down from top right = Control Center.
  if (y2 > y1 + 80 && x1 > DISPLAY_WIDTH * 3 / 4 && y1 < 80) {
    drawScreen(Screen::CONTROL_CENTER);
    return;
  }
  if (currentScreen == Screen::READING) {
    if (readerScrollMode) {
      // Swipe up/down moves a couple of lines.
      if (y2 < y1) readerScrollOffsetLines += 2;
      else if (readerScrollOffsetLines >= 2) readerScrollOffsetLines -= 2;
    } else {
      // Swipe left = next page, swipe right = back.
      if (x2 < x1 - 40 && currentPage < totalPages - 1) currentPage++;
      if (x2 > x1 + 40 && currentPage > 0) currentPage--;
      doFullRefreshIfDue();
    }
    drawReading();
    return;
  }
  // TODO: swipe between Calendar Day/Week/Month, etc.
  Serial.println("onSwipe: TODO");
}

// ---------------------------------------------------------------- timer
void startTimer(uint32_t minutes) {
  timerTotalMs = minutes * 60UL * 1000UL;
  timerEndsAtMs = millis() + timerTotalMs;
  timerRunning = true;
  drawTimer();
}

void checkTimerDone() {
  if (!timerRunning) return;
  if ((int32_t)(millis() - timerEndsAtMs) >= 0) {
    timerRunning = false;
    // On done: screen flashes 1 second and displays "Timer Done".
    // TODO: full-refresh flash (black, 1s, back) + draw "Timer Done".
    Serial.println("Timer Done (flash 1s — TODO: real flash)");
    drawTimer();
  }
}

// ---------------------------------------------------------------- battery
void warnBatteryIfLow() {
  // TODO: read real % from the BQ27220 fuel gauge.
  if (batteryPercent <= BATTERY_WARN_PERCENT && !batteryWarned) {
    batteryWarned = true;
    Serial.println("Battery low (20%) — charge soon");
    // TODO: show a low-battery notice on screen.
  }
  if (batteryPercent > BATTERY_WARN_PERCENT) batteryWarned = false;
}
