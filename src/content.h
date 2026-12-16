#pragma once
//
// content.h — content apps: Morning Digest, News, Homework,
// Flashcards, Habits.
//
// All drawing goes through Ui:: (Serial-logging stubs for now — no
// display.* / GxEPD2 calls anywhere in this module). Hit handling
// uses per-screen drawn-row hit lists kept as static state in
// content.cpp. Full refresh every FULL_REFRESH_EVERY_N_TURNS redraws.
//

#include <Arduino.h>
#include <vector>

#include "data.h"
#include "types.h"

namespace eink {

// Call once at startup with today's date key ("YYYY-MM-DD").
// Resets per-screen state (digest recap, flashcard deck/round).
void contentInit(const String &todayKey);

// --- Morning Digest -------------------------------------------------------
// Locked order: Classes, then Homework, then News.
// Class row: time + title + room. Homework row: title + course + due.
// News row: headline + 1-line summary.
void digestDraw(const HostedData &data, const String &timeStr, uint8_t batteryPct, bool wifiConnected);
// Tap a news row toggles its PHONE flag (persisted, same as News app).
// Tap a class row shows its recap, if it has one.
// Returns true if the tap was handled.
bool digestTap(int16_t x, int16_t y, HostedData &data);

// --- News -----------------------------------------------------------------
// Ground News Last 24: headlines + 1-line summary each.
// Tap a headline toggles the PHONE flag; the flag persists in
// Store::saveJson("news_phone", <JSON array of headlines>).
void newsDraw(const std::vector<NewsItem> &news, const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool newsTap(int16_t x, int16_t y, std::vector<NewsItem> &news);

// --- Homework -------------------------------------------------------------
// Sorted by due date (earliest first), grouped under "Today" /
// "Tomorrow" / date headers. Each row: title, course, due time.
// This replaces the old Homework Tracker (stated in the footer hint).
void homeworkDraw(const std::vector<HomeworkItem> &items, const String &todayKey, const String &timeStr, uint8_t batteryPct, bool wifiConnected);

// --- Flashcards -----------------------------------------------------------
// Decks from Notion (hosted.flashcards). Deck picker (with per-deck
// due counts), then card view: tap to flip front/back, memory trick
// on the back. Modes follow Settings.flashcardMode, changeable in
// the app (persisted via Store::saveSettings):
//   FSRS (default): due cards only, most overdue first; rate
//     Again / Hard / Good / Easy (buttons show the interval each
//     rating would give); Again stays in today's queue, the rest
//     are scheduled by FSRS-5 (see src/fsrs.h).
//   Shuffle / In Order: the original round — Got it drops the card,
//     Still learning recycles it to the end.
// flashcardsTap returns: 0 = not handled, 1 = redraw Flashcards,
// 2 = enter ambient desk mode (caller switches screens).
void flashcardsDraw(const std::vector<Flashcard> &cards, const Settings &settings, const String &timeStr, uint8_t batteryPct, bool wifiConnected);
int flashcardsTap(int16_t x, int16_t y, const std::vector<Flashcard> &cards, Settings &settings);

// --- Ambient desk mode ------------------------------------------------------
// Opt-in Rekadeck-style screen: ONE due flashcard question showing
// persistently (e-ink holds it with no power), tap to reveal the
// answer, rate Again / Hard / Good / Easy, next due card appears.
// Zero-startup: no deck selection — next due card across decks, or
// Settings.ambientDeck if one is chosen in the Flashcards picker.
// Shows reviewed-today vs the daily goal. Entered from Flashcards;
// the on-screen Exit button, the Home circle, and the bottom nav
// Home all leave it. NO auto timeout (locked rule): it stays on
// the card until tapped, and the power button still sleeps to the
// Shelby photo. Partial refresh per card, full refresh every
// FULL_REFRESH_EVERY_N_TURNS redraws (shared content counter).
// ambientTap returns: 0 = not handled, 1 = redraw ambient,
// 2 = exit to Home.
void ambientDraw(const std::vector<Flashcard> &cards, const Settings &settings, const String &timeStr, uint8_t batteryPct, bool wifiConnected);
int ambientTap(int16_t x, int16_t y, const std::vector<Flashcard> &cards, const Settings &settings);
// Call when leaving ambient mode so the next entry starts fresh
// (new next-due card, answer hidden).
void ambientReset();

// --- Habits ---------------------------------------------------------------
// Scripture, Workout, Run, Read. Today checklist (tap to toggle,
// persisted per date key), Mon-Sun week grid, streak per habit,
// week % done, today count on top.
void habitsDraw(const String &todayKey, const String &timeStr, uint8_t batteryPct, bool wifiConnected);
bool habitsTap(int16_t x, int16_t y, const String &todayKey);

}  // namespace eink
