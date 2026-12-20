/*
 * e-ink-display.ino — firmware for Isaiah's e-ink device
 * LILYGO T5 E-Paper S3 Pro Lite, ESP32-S3, 4.7" ED047TC1 540x960
 *
 * App screens live in src/*.cpp and draw through Ui:: (see src/ui.h)
 * into a portrait framebuffer; src/hw.* owns the board (epdiy
 * parallel display driver, GT911 touch, PCA9535 button, BQ27220
 * battery, SD, backlight). The Lite shares the Pro schematic —
 * see src/hw.h for sources. Hold BOOT at power-on for the display
 * test pattern.
 *
 * Locked design (Dec 8, 2026) — see docs/DESIGN.md:
 *  - Arduino framework, epdiy display driver (parallel panel)
 *  - Data: hosted JSON page, morning fetch + tap Refresh (checkbox picker)
 *  - WiFi: hotspot setup on phone, remembers Las Vegas + Rexburg
 *  - Power: off to Isaiah+Shelby photo + time/date, NO auto timeout
 *  - Home circle (capacitive): Home. function button: warm backlight on/off.
 *  - Reader: Apple-Books-style library (continue reading, covers/list,
 *    sort/filter/shelves/status, reading goal + streak), tap middle
 *    for book menu (contents, bookmarks, highlights+notes, search,
 *    dictionary/saved words, Appearance Aa), page + Scroll modes
 *  - Timer: general, presets 5/15/25/45 + custom, flash 1s + "Timer Done"
 *  - Spotify: Now Playing + queue only, via hosted relay (server TODO)
 *  - Games: 9 games, save progress when leaving
 *  - Flashcards: FSRS-5 scheduling (Again/Hard/Good/Easy) is the
 *    default mode; Shuffle / In Order rounds still available.
 *    Ambient desk mode (opt-in, from Flashcards): one due card
 *    always showing, tap to reveal, rate, next due card appears.
 *    Inspired by the Rekadeck; still a multi-app device, and the
 *    no-auto-timeout rule stands (power = Shelby photo).
 *  - Upload books (Reader list / Settings): Isaiah uploads his own
 *    .epub/.txt/.pdf files from phone/laptop over local WiFi (known
 *    network, or the device's EINK-UPLOAD AP) straight to /books
 *    on the TF card. Upload screen shows a QR code of the upload
 *    URL to scan; page supports drag-and-drop. PDF books open as
 *    extracted text. Server runs only while that screen is open.
 *    A random 4-digit PIN shown on that screen must be entered on
 *    the web page before upload/list/delete work.
 *  - Software update (Settings): checks HOSTED_BASE_URL +
 *    /firmware/version.json, downloads + installs a newer .bin
 *    over WiFi into the inactive OTA slot (checksum-verified when
 *    the manifest carries sha256), reboots on success. First
 *    OTA-capable flash is by cable. See src/ota_update.h.
 *  - Sleep photo: /sleep-photo.raw on the TF card (raw 540x960
 *    4bpp, tools/make_sleep_photo.py), full-bleed + time/date;
 *    drawn placeholder + instructions if the file is absent.
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <esp_system.h>

#include "../src/hw.h"

#include "../src/config.h"
#include "../src/data.h"
#include "../src/types.h"
#include "../src/ui.h"
#include "../src/timeutil.h"
#include "../src/store.h"
#include "../src/calendar.h"
#include "../src/content.h"
#include "../src/fsrs.h"
#include "../src/system_apps.h"
#include "../src/spotify.h"
#include "../src/games_a.h"
#include "../src/games_b.h"
#include "../src/reader.h"
#include "../src/book_upload.h"
#include "../src/ota_update.h"
#include "../src/sleep_photo.h"
#include "../src/wifi_setup.h"

using namespace eink;

// Display: ED047TC1 parallel panel via epdiy in src/hw.cpp
// (EINK_USE_EPDIY=1 in the esp32-s3-lite env). No GxEPD2: that is
// an SPI driver and cannot drive this panel.

WiFiMulti wifiMulti;

// ---------------------------------------------------------------- state
enum class Screen {
  HOME,
  DIGEST,
  CALENDAR,
  HOMEWORK,
  READER,       // book list + reading (reader module owns both)
  BOOK_UPLOAD,  // upload your own books over local WiFi (book_upload)
  TIMER,
  SPOTIFY,
  NEWS,
  GAMES_PICKER,
  GAME,         // one of the 9 games is active (see activeGame)
  FLASHCARDS,
  AMBIENT,      // ambient desk mode (one due flashcard, opt-in)
  HABITS,
  WEATHER,
  CAPTURE,
  SETTINGS,
  UPDATE_PICKER,
  CONTROL_CENTER,
  SOFTWARE_UPDATE,  // Settings -> Software update (OTA)
  SLEEP_PHOTO,
};

enum class GameId {
  NONE, CHESS, SUDOKU, SOLITAIRE, MINESWEEPER,
  G2048, BLACKJACK, TRAIL_WEST, PIXEL_PET, POKER
};

static Screen currentScreen = Screen::HOME;
static Screen previousScreen = Screen::HOME;
static GameId activeGame = GameId::NONE;

static eink::HostedData hosted;
static bool hasData = false;
static eink::WeatherData weather;
static eink::Settings settings;

// Clock: PCF8563 RTC when it has a valid time, else the hosted
// JSON's generated_at.
static String currentTimeStr = "12:45 PM";
static String todayKey = "2026-12-08";

// Timer state
static bool timerRunning = false;
static uint32_t timerEndsAtMs = 0;
static uint32_t timerTotalMs = 0;
static uint32_t timerCustomMin = 10;

// Backlight
static bool backlightOn = false;

// Battery: BQ27220 fuel gauge, polled in loop().
static uint8_t batteryPercent = 100;
static bool batteryWarned = false;

// WiFi setup mode (first boot, no saved network in range)
static bool setupMode = false;

// Update picker state (Refresh checkbox picker)
static const char *UPDATE_SECTIONS[6] = {"digest", "calendar", "homework", "news", "flashcards", "reader"};
static const char *UPDATE_LABELS[6] = {"Digest", "Calendar", "Homework", "News", "Flashcards", "Reader"};
static bool updateChecked[6] = {true, true, true, true, true, true};

// Home tile layout (2 columns, locked order)
struct TileDef { const char *title; Screen screen; };
static const TileDef HOME_TILES[13] = {
  {"Digest", Screen::DIGEST}, {"Calendar", Screen::CALENDAR},
  {"Homework", Screen::HOMEWORK}, {"Reader", Screen::READER},
  {"Timer", Screen::TIMER}, {"Spotify", Screen::SPOTIFY},
  {"News", Screen::NEWS}, {"Games", Screen::GAMES_PICKER},
  {"Flashcards", Screen::FLASHCARDS}, {"Habits", Screen::HABITS},
  {"Weather", Screen::WEATHER}, {"Capture", Screen::CAPTURE},
  {"Settings", Screen::SETTINGS},
};

// ---------------------------------------------------------------- forward decls
void setupDisplay();
void applyBacklight();
void pollHardware();
void drawHome();
void drawTimer();
void drawGamesPicker();
void drawUpdatePicker();
void drawSleepPhoto();
void drawScreen(Screen s);
void openBookUpload();
void closeBookUploadToReader();
void goHome();
void sleepToPhoto();
void toggleBacklight();
bool connectWiFi();
void morningFetch();
void refreshSelected(const std::vector<String> &sections);
void onTouch(int16_t x, int16_t y);
void onSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2);
void checkTimerDone();
void warnBatteryIfLow();
void saveActiveGame();
void openGame(GameId g);
void drawActiveGame();
bool tapActiveGame(int16_t x, int16_t y);
String gameStatus(GameId g);

// ---------------------------------------------------------------- setup / loop
void setup() {
  Serial.begin(115200);
  // Diagnostic build: give USB CDC time to enumerate so early prints
  // are not lost, then announce every boot step.
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  delay(1000);
  Serial.println("\n[boot] E-ink Display diagnostic build");
  Serial.printf("[boot] psramFound=%d psramSize=%u freeHeap=%u resetReason=%d\n",
                (int)psramFound(), (unsigned)ESP.getPsramSize(),
                (unsigned)ESP.getFreeHeap(), (int)esp_reset_reason());
  Serial.flush();

  Serial.println("[boot] Hw::begin..."); Serial.flush();
  Hw::begin();  // I2C, GT911, button, battery, epdiy display
  Serial.println("[boot] Hw::begin done, Ui::begin..."); Serial.flush();
  Ui::begin();
  Serial.println("[boot] Store::begin..."); Serial.flush();
  Store::begin();
  Serial.println("[boot] Store done"); Serial.flush();
  settings = Store::loadSettings();
  backlightOn = settings.backlightOn;
  applyBacklight();

  int batt = Hw::batteryPercent();
  if (batt >= 0) batteryPercent = (uint8_t)batt;
  String rtcTime, rtcDate;
  if (Hw::readRtc(rtcTime, rtcDate)) {
    currentTimeStr = rtcTime;
    todayKey = rtcDate;
    Serial.println("RTC time: " + rtcDate + " " + rtcTime);
  }

  Serial.println("[boot] setupDisplay (first frame)..."); Serial.flush();
  setupDisplay();
  Serial.println("[boot] first frame pushed"); Serial.flush();

  // Hold BOOT at power-on: display/touch test pattern, then Home.
  pinMode(PIN_BUTTON_BOOT, INPUT_PULLUP);
  if (digitalRead(PIN_BUTTON_BOOT) == LOW) {
    Serial.println("BOOT held: test pattern for 15s, tap around");
    Ui::drawTestPattern();
    uint32_t until = millis() + 15000;
    while (millis() < until) {
      Hw::TouchEvent ev = Hw::pollTouch();
      if (ev.type != Hw::TouchEvent::NONE) {
        Serial.printf("test touch type=%d ui=(%d,%d)\n", (int)ev.type,
                      ev.x, ev.y);
      }
      delay(10);
    }
  }

  contentInit(todayKey);
  calendarInit(todayKey);

  // WiFi: saved networks first (hotspot setup module), then the
  // config.h placeholders if they were filled in locally.
  if (wifiSetupConnectSaved()) {
    morningFetch();
  } else {
    // No saved WiFi, or none in range: hotspot setup on the phone.
    setupMode = true;
    wifiSetupBegin();
  }

  Serial.println("[boot] drawScreen HOME..."); Serial.flush();
  drawScreen(Screen::HOME);
  Serial.println("[boot] setup complete, entering loop"); Serial.flush();
}

void loop() {
  static uint32_t lastHeartbeatMs = 0;
  if (millis() - lastHeartbeatMs >= 2000) {
    lastHeartbeatMs = millis();
    Serial.printf("[alive] uptime=%lus freeHeap=%u\n",
                  (unsigned long)(millis() / 1000),
                  (unsigned)ESP.getFreeHeap());
    Serial.flush();
    Hw::logPowerStatus();
  }
  pollHardware();

  if (setupMode) {
    wifiSetupLoop();
    if (wifiSetupDone()) setupMode = false;  // restart follows in wifiSetupLoop
    delay(50);
    return;
  }

  // Power button / deep sleep: not wired yet (see README Status).
  // No auto timeout: the last page stays up.

  static uint32_t lastSpotifyTickMs = 0;
  if (millis() - lastSpotifyTickMs >= 1000) {
    lastSpotifyTickMs = millis();
    spotifyTick();
  }
  static uint32_t lastPetTickMs = 0;
  if (millis() - lastPetTickMs >= 60000) {
    lastPetTickMs = millis();
    pixelPetTick(1);  // 1 minute of pet time
  }

  if (currentScreen == Screen::BOOK_UPLOAD && bookUploadLoop()) {
    drawScreen(Screen::BOOK_UPLOAD);  // upload/delete finished: update result
  }

  checkTimerDone();
  warnBatteryIfLow();
  delay(currentScreen == Screen::BOOK_UPLOAD ? 2 : 50);
}

// ---------------------------------------------------------------- display
void setupDisplay() {
  // Display driver init lives in Hw::begin(). First frame is a full
  // refresh so the panel starts from a known state.
  Ui::clear();
  Ui::textCentered(0, Ui::H / 2 - 20, Ui::W, "E-ink Display", 3, true);
  Ui::textCentered(0, Ui::H / 2 + 20, Ui::W, "starting...", 2);
  Ui::refresh(true);
}

void applyBacklight() {
  Hw::setBacklight(backlightOn, settings.backlightBrightness);
}

// Touch (GT911), function button (backlight), battery + clock poll.
void pollHardware() {
  if (Hw::pollUserButtonTap()) toggleBacklight();

  Hw::TouchEvent ev = Hw::pollTouch();
  if (ev.type == Hw::TouchEvent::HOME) {
    if (currentScreen == Screen::SLEEP_PHOTO) goHome();
    else goHome();
  } else if (ev.type == Hw::TouchEvent::TAP) {
    onTouch(ev.x, ev.y);
  } else if (ev.type == Hw::TouchEvent::SWIPE) {
    onSwipe(ev.x, ev.y, ev.x2, ev.y2);
  }

  static uint32_t lastBattMs = 0;
  if (millis() - lastBattMs >= 30000) {
    lastBattMs = millis();
    int batt = Hw::batteryPercent();
    if (batt >= 0) batteryPercent = (uint8_t)batt;
    String rtcTime, rtcDate;
    if (Hw::readRtc(rtcTime, rtcDate)) {
      currentTimeStr = rtcTime;
      todayKey = rtcDate;
    }
  }
}

// ---------------------------------------------------------------- screens
void drawHome() {
  // Tiles only, in the locked order, 2 big columns. No next-class /
  // next-homework preview. iPhone-style status bar on top.
  Ui::clear();
  Ui::statusBar(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
  const int16_t tileW = (Ui::W - 36) / 2;
  const int16_t tileH = 110;
  for (int i = 0; i < 13; i++) {
    int16_t x = 12 + (i % 2) * (tileW + 12);
    int16_t y = Ui::CONTENT_Y + 8 + (i / 2) * (tileH + 10);
    String sub = "";
    if (HOME_TILES[i].screen == Screen::HOMEWORK && hasData) {
      sub = String(hosted.homework.size()) + " due";
    } else if (HOME_TILES[i].screen == Screen::FLASHCARDS && hasData) {
      sub = String(fsrsDueCount(hosted.flashcards, todayKey)) + " due";
    } else if (HOME_TILES[i].screen == Screen::NEWS && hasData) {
      sub = String(hosted.news.size()) + " stories";
    } else if (HOME_TILES[i].screen == Screen::READER && readerIsOpen()) {
      sub = readerCurrentTitle();
    }
    Ui::tile(x, y, tileW, tileH, HOME_TILES[i].title, sub);
  }
  Ui::refresh(false);
}

void drawTimer() {
  Ui::clear();
  Ui::statusBar(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
  Ui::header("Timer");
  if (timerRunning) {
    uint32_t leftMs = timerEndsAtMs > millis() ? timerEndsAtMs - millis() : 0;
    uint32_t leftMin = leftMs / 60000;
    uint32_t leftSec = (leftMs / 1000) % 60;
    String t = String(leftMin) + ":" + (leftSec < 10 ? "0" : "") + String(leftSec);
    Ui::textCentered(0, 300, Ui::W, t, 3, true);
    Ui::progressBar(60, 380, Ui::W - 120, 20,
                    timerTotalMs > 0 ? 1.0f - (float)leftMs / (float)timerTotalMs : 0);
    Ui::button(170, 440, 200, 56, "Stop");
  } else {
    Ui::text(12, Ui::CONTENT_Y + 60, "Presets:", 2, true);
    int16_t x = 12;
    for (int i = 0; i < 4; i++) {
      String label = String(TIMER_PRESETS_MIN[i]) + " min";
      Ui::button(x, Ui::CONTENT_Y + 90, 120, 52, label);
      x += 132;
    }
    Ui::button(12, Ui::CONTENT_Y + 160, 200, 52,
               "Custom: " + String(timerCustomMin) + " min");
    Ui::footerHint("Tap a preset to start. Custom adds 5 min per tap.");
  }
  Ui::refresh(false);
}

void drawGamesPicker() {
  Ui::clear();
  Ui::statusBar(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
  Ui::header("Games");
  struct Row { const char *name; GameId id; };
  static const Row rows[9] = {
    {"Chess", GameId::CHESS}, {"Sudoku", GameId::SUDOKU},
    {"Solitaire", GameId::SOLITAIRE}, {"Minesweeper", GameId::MINESWEEPER},
    {"2048", GameId::G2048}, {"Blackjack", GameId::BLACKJACK},
    {"Trail West", GameId::TRAIL_WEST}, {"Pixel Pet", GameId::PIXEL_PET},
    {"Poker", GameId::POKER},
  };
  for (int i = 0; i < 9; i++) {
    int16_t y = Ui::CONTENT_Y + 60 + i * 86;
    Ui::button(12, y, Ui::W - 24, 72, rows[i].name);
    Ui::text(24, y + 44, gameStatus(rows[i].id), 1);
  }
  Ui::footerHint("Progress saves when you leave a game.");
  Ui::refresh(false);
}

void drawUpdatePicker() {
  // Refresh checkbox picker: tick what you want, hit Update.
  Ui::clear();
  Ui::statusBar(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
  Ui::header("Update");
  for (int i = 0; i < 6; i++) {
    Ui::checkbox(16, Ui::CONTENT_Y + 60 + i * 52, UPDATE_LABELS[i], updateChecked[i]);
  }
  Ui::button(12, Ui::CONTENT_Y + 60 + 6 * 52 + 20, 150, 52, "Select all");
  Ui::button(174, Ui::CONTENT_Y + 60 + 6 * 52 + 20, 120, 52, "Clear");
  Ui::button(306, Ui::CONTENT_Y + 60 + 6 * 52 + 20, 150, 52, "Update");
  Ui::refresh(false);
}

void drawSleepPhoto() {
  // Off / picture frame: Isaiah + Shelby snow photo, full-bleed
  // 540x960, 16 grey, with time/date on top. Tap / Power wakes.
  // The photo is /sleep-photo.raw on the TF card (raw 4bpp, made
  // by tools/make_sleep_photo.py); missing file = drawn
  // placeholder with instructions. See src/sleep_photo.h.
  sleepPhotoDraw(currentTimeStr, todayKey);
}

void drawActiveGame() {
  bool wifi = WiFi.status() == WL_CONNECTED;
  switch (activeGame) {
    case GameId::CHESS: chessDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::SUDOKU: sudokuDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::SOLITAIRE: solitaireDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::MINESWEEPER: minesweeperDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::G2048: game2048Draw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::BLACKJACK: blackjackDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::TRAIL_WEST: trailWestDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::PIXEL_PET: pixelPetDraw(currentTimeStr, batteryPercent, wifi); break;
    case GameId::POKER: pokerDraw(currentTimeStr, batteryPercent, wifi); break;
    default: drawGamesPicker(); break;
  }
}

String gameStatus(GameId g) {
  switch (g) {
    case GameId::CHESS: return chessStatus();
    case GameId::SUDOKU: return sudokuStatus();
    case GameId::SOLITAIRE: return solitaireStatus();
    case GameId::MINESWEEPER: return minesweeperStatus();
    case GameId::G2048: return game2048Status();
    case GameId::BLACKJACK: return blackjackStatus();
    case GameId::TRAIL_WEST: return trailWestStatus();
    case GameId::PIXEL_PET: return pixelPetStatus();
    case GameId::POKER: return pokerStatus();
    default: return String("");
  }
}

void saveActiveGame() {
  switch (activeGame) {
    case GameId::CHESS: chessSave(); break;
    case GameId::SUDOKU: sudokuSave(); break;
    case GameId::SOLITAIRE: solitaireSave(); break;
    case GameId::MINESWEEPER: minesweeperSave(); break;
    case GameId::G2048: game2048Save(); break;
    case GameId::BLACKJACK: blackjackSave(); break;
    case GameId::TRAIL_WEST: trailWestSave(); break;
    case GameId::PIXEL_PET: pixelPetSave(); break;
    case GameId::POKER: pokerSave(); break;
    default: break;
  }
}

bool loadGameInto(GameId g) {
  switch (g) {
    case GameId::CHESS: return chessLoad();
    case GameId::SUDOKU: return sudokuLoad();
    case GameId::SOLITAIRE: return solitaireLoad();
    case GameId::MINESWEEPER: return minesweeperLoad();
    case GameId::G2048: return game2048Load();
    case GameId::BLACKJACK: return blackjackLoad();
    case GameId::TRAIL_WEST: return trailWestLoad();
    case GameId::PIXEL_PET: return pixelPetLoad();
    case GameId::POKER: return pokerLoad();
    default: return false;
  }
}

void openGame(GameId g) {
  activeGame = g;
  if (!loadGameInto(g)) {
    switch (g) {
      case GameId::CHESS: chessNewGame(); break;
      case GameId::SUDOKU: sudokuNewGame(); break;
      case GameId::SOLITAIRE: solitaireNewGame(); break;
      case GameId::MINESWEEPER: minesweeperNewGame(); break;
      case GameId::G2048: game2048NewGame(); break;
      case GameId::BLACKJACK: blackjackNewGame(); break;
      case GameId::TRAIL_WEST: trailWestNewGame(); break;
      case GameId::PIXEL_PET: pixelPetNewGame(); break;
      case GameId::POKER: pokerNewGame(); break;
      default: break;
    }
  }
  drawScreen(Screen::GAME);
}

bool tapActiveGame(int16_t x, int16_t y) {
  switch (activeGame) {
    case GameId::CHESS: return chessTap(x, y);
    case GameId::SUDOKU: return sudokuTap(x, y);
    case GameId::SOLITAIRE: return solitaireTap(x, y);
    case GameId::MINESWEEPER: return minesweeperTap(x, y);
    case GameId::G2048: return game2048Tap(x, y);
    case GameId::BLACKJACK: return blackjackTap(x, y);
    case GameId::TRAIL_WEST: return trailWestTap(x, y);
    case GameId::PIXEL_PET: return pixelPetTap(x, y);
    case GameId::POKER: return pokerTap(x, y);
    default: return false;
  }
}

void drawScreen(Screen s) {
  previousScreen = currentScreen;
  currentScreen = s;
  bool wifi = WiFi.status() == WL_CONNECTED;
  switch (s) {
    case Screen::HOME: drawHome(); break;
    case Screen::DIGEST: digestDraw(hosted, currentTimeStr, batteryPercent, wifi); break;
    case Screen::CALENDAR: calendarDraw(hosted.calendar, currentTimeStr, batteryPercent, wifi); break;
    case Screen::HOMEWORK: homeworkDraw(hosted.homework, todayKey, currentTimeStr, batteryPercent, wifi); break;
    case Screen::READER:
      // Re-scan /books on every entry to the list, so books added
      // via Upload books (or copied to the card) appear with no
      // reboot. An open book keeps its place.
      readerSyncSettings(settings);
      readerSetTodayKey(todayKey);
      if (!readerIsOpen()) readerListBooks(hosted.books);
      readerDraw(currentTimeStr, batteryPercent, wifi);
      break;
    case Screen::BOOK_UPLOAD: bookUploadDraw(currentTimeStr, batteryPercent); break;
    case Screen::TIMER: drawTimer(); break;
    case Screen::SPOTIFY: spotifyDraw(currentTimeStr, batteryPercent, wifi); break;
    case Screen::NEWS: newsDraw(hosted.news, currentTimeStr, batteryPercent, wifi); break;
    case Screen::GAMES_PICKER: drawGamesPicker(); break;
    case Screen::GAME: drawActiveGame(); break;
    case Screen::FLASHCARDS: flashcardsDraw(hosted.flashcards, settings, currentTimeStr, batteryPercent, wifi); break;
    case Screen::AMBIENT: ambientDraw(hosted.flashcards, settings, currentTimeStr, batteryPercent, wifi); break;
    case Screen::HABITS: habitsDraw(todayKey, currentTimeStr, batteryPercent, wifi); break;
    case Screen::WEATHER: weatherDraw(weather, currentTimeStr, batteryPercent, wifi); break;
    case Screen::CAPTURE: captureDraw(currentTimeStr, batteryPercent, wifi); break;
    case Screen::SETTINGS: settingsDraw(settings, currentTimeStr, batteryPercent, wifi); break;
    case Screen::UPDATE_PICKER: drawUpdatePicker(); break;
    case Screen::CONTROL_CENTER: controlCenterDraw(wifi, WiFi.SSID(), batteryPercent, settings); break;
    case Screen::SOFTWARE_UPDATE: otaDraw(currentTimeStr, batteryPercent, wifi); break;
    case Screen::SLEEP_PHOTO: drawSleepPhoto(); break;
  }
}

void openBookUpload() {
  // Feedback first: joining saved WiFi can block for a few seconds.
  Ui::clear();
  Ui::statusBar(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
  Ui::header("Upload books");
  Ui::textWrapped(12, Ui::CONTENT_Y + 64, Ui::W - 24,
                  "Starting the upload page...", 2);
  Ui::refresh(false);
  bookUploadBegin();  // known WiFi, else EINK-UPLOAD AP; no-SD handled inside
  drawScreen(Screen::BOOK_UPLOAD);
}

void closeBookUploadToReader() {
  bookUploadStop();  // server + AP off; Reader re-scans /books on entry
  drawScreen(Screen::READER);
}

void goHome() {
  if (currentScreen == Screen::GAME) saveActiveGame();
  if (currentScreen == Screen::AMBIENT) ambientReset();  // Home circle exits ambient
  if (currentScreen == Screen::BOOK_UPLOAD) bookUploadStop();  // Home circle exits upload
  if (currentScreen == Screen::READER && readerIsOpen()) readerCloseBook();
  drawScreen(Screen::HOME);
}

// ---------------------------------------------------------------- power / sleep
void sleepToPhoto() {
  // Power button: sleep to the photo + time/date picture frame.
  // NO auto timeout — this is only called from the power button.
  if (currentScreen == Screen::GAME) saveActiveGame();
  if (currentScreen == Screen::AMBIENT) ambientReset();
  if (currentScreen == Screen::BOOK_UPLOAD) bookUploadStop();
  if (readerIsOpen()) readerCloseBook();
  drawScreen(Screen::SLEEP_PHOTO);
  // TODO: deep sleep (esp_deep_sleep_start), wake on power button /
  // touch. Keep the photo on screen while asleep.
  Serial.println("sleepToPhoto: TODO — deep sleep, wake on power/touch");
}

// ---------------------------------------------------------------- backlight
void toggleBacklight() {
  backlightOn = !backlightOn;
  settings.backlightOn = backlightOn;
  Store::saveSettings(settings);
  applyBacklight();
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

// ---------------------------------------------------------------- data fetch
void morningFetch() {
  Serial.println("morningFetch: fetching hosted JSON…");
  eink::HostedData fresh;
  if (eink::fetchHostedData(fresh)) {
    hosted = fresh;
    hasData = true;
    if (fresh.generatedAt.length() >= 10) {
      todayKey = fresh.generatedAt.substring(0, 10);
      contentInit(todayKey);
      calendarInit(todayKey);
    }
    // Weather + Spotify parse their own sections out of the raw JSON.
    String raw;
    if (eink::fetchHostedJson(raw)) {
      weather = parseWeatherJson(raw);
      spotifyUpdateFromHosted(parseSpotifyJson(raw));
    }
    // Send FSRS ratings/states to the hosted page. Server side is
    // TODO (like the Spotify relay); no-op while the hosted URL is
    // still the placeholder. Ratings stay safe on-device either way.
    fsrsPostSync(todayKey);
    Serial.println("morningFetch: ok");
  } else {
    Serial.println("morningFetch: failed — keeping last data");
  }
}

void refreshSelected(const std::vector<String> &sections) {
  Serial.println("refreshSelected: fetching checked sections…");
  if (eink::fetchSelected(sections, hosted)) {
    hasData = true;
    String raw;
    if (eink::fetchHostedJson(raw)) {
      weather = parseWeatherJson(raw);
      spotifyUpdateFromHosted(parseSpotifyJson(raw));
    }
    Serial.println("refreshSelected: ok");
  } else {
    Serial.println("refreshSelected: failed — keeping last data");
  }
}

// ---------------------------------------------------------------- touch
void onTouch(int16_t x, int16_t y) {
  // Capacitive Home circle is handled in pollHardware() (GT911
  // point below the panel -> goHome()).

  if (currentScreen == Screen::SLEEP_PHOTO) {
    goHome();  // tap to wake from the photo
    return;
  }

  // Bottom nav bar: Back / Home / Refresh.
  if (y >= Ui::H - Ui::NAV_BAR_H) {
    if (x < Ui::W / 3) {
      // Back: leave a game (saving it) or a book, else Home.
      if (currentScreen == Screen::GAME) { saveActiveGame(); drawScreen(Screen::GAMES_PICKER); return; }
      if (currentScreen == Screen::BOOK_UPLOAD) { closeBookUploadToReader(); return; }
      if (currentScreen == Screen::SOFTWARE_UPDATE) { drawScreen(Screen::SETTINGS); return; }
      if (currentScreen == Screen::AMBIENT) { ambientReset(); drawScreen(Screen::FLASHCARDS); return; }
      if (currentScreen == Screen::READER && readerBack()) { drawScreen(Screen::READER); return; }
      goHome();
    } else if (x < 2 * Ui::W / 3) {
      goHome();
    } else if (currentScreen == Screen::BOOK_UPLOAD) {
      drawScreen(Screen::BOOK_UPLOAD);  // Refresh would strand the server; stay
    } else if (currentScreen == Screen::SOFTWARE_UPDATE) {
      drawScreen(Screen::SOFTWARE_UPDATE);  // stay; check is on-screen
    } else {
      drawScreen(Screen::UPDATE_PICKER);
    }
    return;
  }

  switch (currentScreen) {
    case Screen::HOME: {
      const int16_t tileW = (Ui::W - 36) / 2;
      const int16_t tileH = 110;
      for (int i = 0; i < 13; i++) {
        int16_t tx = 12 + (i % 2) * (tileW + 12);
        int16_t ty = Ui::CONTENT_Y + 8 + (i / 2) * (tileH + 10);
        if (x >= tx && x < tx + tileW && y >= ty && y < ty + tileH) {
          drawScreen(HOME_TILES[i].screen);
          return;
        }
      }
      break;
    }
    case Screen::DIGEST:
      if (digestTap(x, y, hosted)) drawScreen(Screen::DIGEST);
      break;
    case Screen::CALENDAR:
      if (calendarTap(x, y, hosted.calendar)) drawScreen(Screen::CALENDAR);
      break;
    case Screen::HOMEWORK:
      break;  // list only, no taps yet
    case Screen::READER: {
      int action = readerTap(x, y, settings);
      if (action == 2) openBookUpload();
      else if (action == 1) drawScreen(Screen::READER);
      break;
    }
    case Screen::BOOK_UPLOAD:
      if (bookUploadTap(x, y)) closeBookUploadToReader();  // Exit button
      break;
    case Screen::TIMER: {
      if (timerRunning) {
        if (x >= 170 && x < 370 && y >= 440 && y < 496) {
          timerRunning = false;
          drawTimer();
        }
      } else {
        int16_t bx = 12;
        for (int i = 0; i < 4; i++) {
          if (x >= bx && x < bx + 120 && y >= Ui::CONTENT_Y + 90 && y < Ui::CONTENT_Y + 142) {
            timerTotalMs = (uint32_t)TIMER_PRESETS_MIN[i] * 60UL * 1000UL;
            timerEndsAtMs = millis() + timerTotalMs;
            timerRunning = true;
            drawTimer();
            return;
          }
          bx += 132;
        }
        if (x >= 12 && x < 212 && y >= Ui::CONTENT_Y + 160 && y < Ui::CONTENT_Y + 212) {
          timerTotalMs = timerCustomMin * 60UL * 1000UL;
          timerEndsAtMs = millis() + timerTotalMs;
          timerRunning = true;
          timerCustomMin += 5;  // next custom tap adds 5 min
          drawTimer();
        }
      }
      break;
    }
    case Screen::SPOTIFY:
      if (!spotifyTap(x, y)) {
        // The Refresh button (shown only when nothing is playing) is
        // not handled by the module: re-fetch hosted data then.
        if (!spotifyState().playing) {
          morningFetch();
          drawScreen(Screen::SPOTIFY);
        }
      } else {
        drawScreen(Screen::SPOTIFY);
      }
      break;
    case Screen::NEWS:
      if (newsTap(x, y, hosted.news)) drawScreen(Screen::NEWS);
      break;
    case Screen::GAMES_PICKER: {
      static const GameId ids[9] = {GameId::CHESS, GameId::SUDOKU, GameId::SOLITAIRE,
        GameId::MINESWEEPER, GameId::G2048, GameId::BLACKJACK,
        GameId::TRAIL_WEST, GameId::PIXEL_PET, GameId::POKER};
      for (int i = 0; i < 9; i++) {
        int16_t ry = Ui::CONTENT_Y + 60 + i * 86;
        if (y >= ry && y < ry + 72 && x >= 12 && x < Ui::W - 12) {
          openGame(ids[i]);
          return;
        }
      }
      break;
    }
    case Screen::GAME:
      if (tapActiveGame(x, y)) drawScreen(Screen::GAME);
      break;
    case Screen::FLASHCARDS: {
      int action = flashcardsTap(x, y, hosted.flashcards, settings);
      if (action == 2) {
        drawScreen(Screen::AMBIENT);  // enter ambient desk mode
      } else if (action == 1) {
        settings = Store::loadSettings();  // mode/deck may have changed
        drawScreen(Screen::FLASHCARDS);
      }
      break;
    }
    case Screen::AMBIENT: {
      int action = ambientTap(x, y, hosted.flashcards, settings);
      if (action == 2) goHome();  // Exit button (Home circle does this too)
      else if (action == 1) drawScreen(Screen::AMBIENT);
      break;
    }
    case Screen::HABITS:
      if (habitsTap(x, y, todayKey)) drawScreen(Screen::HABITS);
      break;
    case Screen::WEATHER:
      break;
    case Screen::CAPTURE: {
      // created ISO: today + current time (RTC TODO — date only is fine).
      String iso = todayKey + "T12:00:00-07:00";
      if (captureTap(x, y, iso)) drawScreen(Screen::CAPTURE);
      else captureDraw(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
      break;
    }
    case Screen::SETTINGS: {
      int action = settingsTap(x, y, settings);
      if (action == 2) {
        openBookUpload();  // Upload books row
      } else if (action == 3) {
        drawScreen(Screen::SOFTWARE_UPDATE);  // Software update row
      } else if (action == 1) {
        settings = Store::loadSettings();
        backlightOn = settings.backlightOn;
        applyBacklight();
        drawScreen(Screen::SETTINGS);
      }
      break;
    }
    case Screen::UPDATE_PICKER: {
      int16_t baseY = Ui::CONTENT_Y + 60;
      for (int i = 0; i < 6; i++) {
        int16_t ry = baseY + i * 52;
        if (y >= ry && y < ry + 40 && x >= 16 && x < Ui::W - 16) {
          updateChecked[i] = !updateChecked[i];
          drawUpdatePicker();
          return;
        }
      }
      int16_t by = baseY + 6 * 52 + 20;
      if (y >= by && y < by + 52) {
        if (x >= 12 && x < 162) {
          for (int i = 0; i < 6; i++) updateChecked[i] = true;
          drawUpdatePicker();
        } else if (x >= 174 && x < 294) {
          for (int i = 0; i < 6; i++) updateChecked[i] = false;
          drawUpdatePicker();
        } else if (x >= 306 && x < 456) {
          std::vector<String> sections;
          for (int i = 0; i < 6; i++) if (updateChecked[i]) sections.push_back(UPDATE_SECTIONS[i]);
          if (!sections.empty()) refreshSelected(sections);
          goHome();
        }
      }
      break;
    }
    case Screen::CONTROL_CENTER: {
      bool refreshPressed = false, wifiTogglePressed = false;
      if (controlCenterTap(x, y, settings, refreshPressed, wifiTogglePressed)) {
        settings = Store::loadSettings();
        backlightOn = settings.backlightOn;
        applyBacklight();
        if (refreshPressed) drawScreen(Screen::UPDATE_PICKER);
        else if (wifiTogglePressed) {
          if (WiFi.status() == WL_CONNECTED) WiFi.disconnect();
          else connectWiFi();
          drawScreen(Screen::CONTROL_CENTER);
        } else {
          drawScreen(Screen::CONTROL_CENTER);
        }
      }
      break;
    }
    case Screen::SOFTWARE_UPDATE: {
      int action = otaTap(x, y);  // check/install block; success reboots
      if (action == 2) drawScreen(Screen::SETTINGS);
      else if (action == 1) drawScreen(Screen::SOFTWARE_UPDATE);
      break;
    }
    default:
      break;
  }
}

void onSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
  if (currentScreen == Screen::BOOK_UPLOAD) return;  // server stays until Exit/Home
  // Drag down from top right = Control Center.
  if (y2 > y1 + 80 && x1 > Ui::W * 3 / 4 && y1 < 80) {
    drawScreen(Screen::CONTROL_CENTER);
    return;
  }
  if (currentScreen == Screen::CALENDAR) {
    if (calendarSwipe(x1, y1, x2, y2)) drawScreen(Screen::CALENDAR);
    return;
  }
  if (currentScreen == Screen::READER) {
    if (readerSwipe(x1, y1, x2, y2, settings)) drawScreen(Screen::READER);
    return;
  }
  Serial.println("onSwipe: unhandled");
}

// ---------------------------------------------------------------- timer
void checkTimerDone() {
  if (!timerRunning) return;
  if ((int32_t)(millis() - timerEndsAtMs) >= 0) {
    timerRunning = false;
    // On done: screen flashes 1 second and displays "Timer Done".
    if (settings.timerFlashOnDone) Ui::flashBlack(1000);
    Ui::clear();
    Ui::statusBar(currentTimeStr, batteryPercent, WiFi.status() == WL_CONNECTED);
    Ui::textCentered(0, Ui::H / 2 - 20, Ui::W, "Timer Done", 3, true);
    Ui::refresh(true);
    Serial.println("Timer Done");
  }
}

// ---------------------------------------------------------------- battery
void warnBatteryIfLow() {
  // batteryPercent is polled from the BQ27220 in pollHardware().
  if (batteryPercent <= settings.batteryWarnPercent && !batteryWarned) {
    batteryWarned = true;
    Serial.println("Battery low (20%) — charge soon");
    // TODO: show a low-battery notice on screen.
  }
  if (batteryPercent > settings.batteryWarnPercent) batteryWarned = false;
}
