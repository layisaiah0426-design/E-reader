#pragma once
//
// types.h — shared data types for app screens.
// No display / WiFi dependencies here, so every module can include it.
//

#include <Arduino.h>
#include <vector>

namespace eink {

// ---------------------------------------------------------------- settings
// General Settings app + per-app settings. All changeable by taps, no code.
struct Settings {
  uint8_t fontSize = 2;        // 1 = small, 2 = medium, 3 = large (Reader)
  bool readerScrollMode = false;  // false = page mode, true = endless scroll
  bool backlightOn = false;
  uint8_t backlightBrightness = 128;  // 0-255
  uint8_t batteryWarnPercent = 20;
  bool morningFetchEnabled = true;
  bool newsShowSummary = true;   // headlines + 1-line summary
  uint8_t flashcardMode = 2;     // 0 = Shuffle, 1 = In Order, 2 = FSRS (default)
  uint8_t flashcardDailyGoal = 20;  // cards/day goal (ambient counter)
  String ambientDeck = "";       // ambient desk mode deck; "" = all decks
  uint8_t calendarDefaultView = 0;  // 0 = Day, 1 = Week, 2 = Month
  bool timerFlashOnDone = true;
  uint8_t readerLineSpacing = 1; // 0 tight, 1 normal, 2 wide
  uint8_t readerMargin = 1;      // 0 narrow, 1 normal, 2 wide
  bool readerJustify = false;
  uint8_t readerTheme = 0;       // 0 white, 1 light grey, 2 dark inverted
  uint8_t readerPageAnim = 0;    // 0 none, 1 flash
  uint8_t readingGoalMin = 20;   // minutes/day goal
  bool libraryCoverView = false; // false list, true cover grid
  uint8_t librarySort = 0;       // 0 title, 1 recently opened, 2 recently added
  uint8_t libraryFilter = 0;     // 0 all, 1 reading, 2 finished, 3 want to read
  bool readerDyslexiaPreset = false;  // wider letter/word spacing + bold
  bool readerRuler = false;      // reading-ruler band on current line
  uint8_t readerFontFamily = 0;  // 0 Sans, 1 Serif, 2 Mono (Reader body)
};

// One-tap dyslexia-friendly preset (Reader Aa settings). Turning
// it on sets wide line spacing, wide margins, left-aligned text
// (no justification) and the reading ruler; letter/word spacing
// and bold glyphs follow the flag itself in reader.cpp. The
// individual Aa rows stay adjustable afterwards — changing one
// does not turn the preset's letter spacing off. Turning the
// preset off only clears the flag + ruler; spacing/margin values
// stay where they are for the user to tweak.
inline void applyReaderDyslexiaPreset(Settings &s, bool on) {
  s.readerDyslexiaPreset = on;
  if (on) {
    s.readerLineSpacing = 2;  // wide
    s.readerMargin = 2;       // wide
    s.readerJustify = false;  // left-aligned
    s.readerRuler = true;
  } else {
    s.readerRuler = false;
  }
}

// ---------------------------------------------------------------- weather
struct ForecastDay {
  String day;       // "Tue"
  String condition; // "Sunny", "Snow", ...
  int highC = 0;
  int lowC = 0;
};

struct WeatherData {
  String location;  // "Rexburg, ID"
  String condition;
  int tempC = 0;
  int highC = 0;
  int lowC = 0;
  int humidity = 0;   // %
  int windKph = 0;
  String updatedAt;   // ISO
  std::vector<ForecastDay> forecast;  // up to 5 days
};

// ---------------------------------------------------------------- spotify
struct SpotifyTrack {
  String title;
  String artist;
  int durationSec = 0;
};

struct SpotifyState {
  bool playing = false;
  SpotifyTrack current;
  int positionSec = 0;
  int volume = 50;  // 0-100
  std::vector<SpotifyTrack> queue;  // up next, no playlists
  String lastError;  // e.g. "phone not playing" / "relay unavailable"
};

// ---------------------------------------------------------------- capture
struct CaptureNote {
  String text;
  String createdIso;
  bool synced = false;  // synced to Notion on the next fetch
};

// ---------------------------------------------------------------- habits
// One day of habits, stored as a bitmask (bit0 Scripture, bit1 Workout,
// bit2 Run, bit3 Read) keyed by date "YYYY-MM-DD".
static const uint8_t HABIT_SCRIPTURE = 0x01;
static const uint8_t HABIT_WORKOUT   = 0x02;
static const uint8_t HABIT_RUN       = 0x04;
static const uint8_t HABIT_READ      = 0x08;
static const char *const HABIT_NAMES[4] = {"Scripture", "Workout", "Run", "Read"};

// ---------------------------------------------------------------- games
// A saved game is an opaque JSON blob keyed by game name, e.g. "chess".
// Each game module owns its own schema (see src/games_*.h).
struct GameSave {
  String game;
  String stateJson;
};

}  // namespace eink
