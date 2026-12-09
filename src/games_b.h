#pragma once
//
// games_b.h — Games B module: 2048, Blackjack, Trail West (mini Oregon
// Trail), Pixel Pet (Tamagotchi-style), Poker (Texas Hold'em vs computer).
//
// All games are turn-based and tap-only, black/white/grey, e-ink friendly.
// Every game saves progress on exit via Store::saveGame(gameName, stateJson)
// and restores it via Store::loadGame(gameName). Full refresh every 4th
// move (Ui::refresh(true)); partial refresh otherwise.
//
// Drawing goes through Ui:: only — no display.* / GxEPD2 calls here.
// Cards are drawn as ASCII text (e.g. "A-S", "10-H"); suits are S H D C.
//

#include <Arduino.h>

namespace eink {

// ------------------------------------------------------------------ 2048
void game2048NewGame();
void game2048Draw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool game2048Tap(int16_t x, int16_t y);
void game2048Save();
bool game2048Load();
const char *game2048Name();
String game2048Status();

// -------------------------------------------------------------- Blackjack
void blackjackNewGame();
void blackjackDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool blackjackTap(int16_t x, int16_t y);
void blackjackSave();
bool blackjackLoad();
const char *blackjackName();
String blackjackStatus();

// -------------------------------------------------------------- Trail West
void trailWestNewGame();
void trailWestDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool trailWestTap(int16_t x, int16_t y);
void trailWestSave();
bool trailWestLoad();
const char *trailWestName();
String trailWestStatus();

// --------------------------------------------------------------- Pixel Pet
void pixelPetNewGame();
void pixelPetDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool pixelPetTap(int16_t x, int16_t y);
// Apply time decay: call from the main loop with minutes elapsed since
// the last tick (e.g. once a minute, or with the whole gap after sleep).
void pixelPetTick(uint32_t elapsedMinutes);
void pixelPetSave();
bool pixelPetLoad();
const char *pixelPetName();
String pixelPetStatus();

// ------------------------------------------------------------------- Poker
void pokerNewGame();
void pokerDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool pokerTap(int16_t x, int16_t y);
void pokerSave();
bool pokerLoad();
const char *pokerName();
String pokerStatus();

}  // namespace eink
