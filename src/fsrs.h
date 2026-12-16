#pragma once
//
// fsrs.h — FSRS spaced repetition for Flashcards + ambient desk mode.
//
// Inspired by the Rekadeck (Kaleab Afework, "My Phone Ruined
// Studying, So I Built This"): one question always showing, tap to
// reveal, rate Again / Hard / Good / Easy, next due card appears.
// Ours stays a multi-app device — FSRS is the default Flashcards
// review mode and ambient mode is an opt-in screen inside it.
//
// Algorithm: FSRS-5 with the published default parameters (19
// weights, desired retention 0.90), implemented in fsrs.cpp.
// Scheduling is at day granularity (the device clock is a date key):
// Again = relearn today (the card stays in today's queue), Hard /
// Good / Easy = increasing day intervals from the card's stability.
// See README.md / docs/DESIGN.md for the exact formulas used.
//
// Per-card state (stability, difficulty, due date, last review,
// reps, lapses) persists in /fsrs.json on the SD card when one is
// present, otherwise in NVS via Store. Cards are identified by
// deck + front text, so editing a card's front in Notion makes it a
// new card (its old state stays in the file, harmlessly unused).
//

#include <Arduino.h>
#include <vector>

#include "data.h"

namespace eink {

// Anki / Rekadeck rating scale.
enum class FsrsRating : uint8_t { Again = 1, Hard = 2, Good = 3, Easy = 4 };

// Persisted per-card memory state.
struct FsrsCardState {
  String deck;
  String front;
  float stability = 0.0f;    // days; interval at 90% retention ~= this
  float difficulty = 0.0f;   // 1 (easy) .. 10 (hard)
  String dueKey;             // "YYYY-MM-DD" the card is next due
  String lastReviewKey;      // "YYYY-MM-DD" of the last rating
  int reps = 0;              // total ratings
  int lapses = 0;            // Again ratings after graduating to review
  uint8_t state = 0;         // 0 = new, 1 = learning/relearning, 2 = review
  bool isNew = true;         // no saved state yet
};

struct FsrsResult {
  int intervalDays = 0;  // 0 = due again today (relearn)
  String dueKey;         // today + intervalDays
  float stability = 0.0f;
  float difficulty = 0.0f;
};

// Call once at startup (contentInit does this) with today's date key.
void fsrsInit(const String &todayKey);

// Stable short id for sync payloads (FNV-1a hash of deck + front).
String fsrsCardId(const String &deck, const String &front);

// Saved state for a card, or a fresh isNew state if never rated.
FsrsCardState fsrsStateFor(const Flashcard &card);

// True if the card should be reviewed today: never rated, or its
// due date is today or earlier.
bool fsrsIsDue(const Flashcard &card, const String &todayKey);

// Due / new counts, optionally limited to one deck ("" = all decks).
int fsrsDueCount(const std::vector<Flashcard> &cards, const String &todayKey,
                 const String &deckFilter = "");
int fsrsNewCount(const std::vector<Flashcard> &cards, const String &deckFilter = "");

// Index of the next card to show: most-overdue reviewed cards first
// (earliest due date), then new cards in hosted order. -1 if none
// due. excludeId (a fsrsCardId) is skipped when another due card
// exists — ambient mode uses it so an Again card does not repeat
// immediately while other due cards are waiting.
int fsrsNextDueIndex(const std::vector<Flashcard> &cards, const String &todayKey,
                     const String &deckFilter = "", const String &excludeId = "");

// Interval a rating would give this card today, without saving
// anything. 0 = again today. Used for the rating-button labels.
int fsrsPreviewIntervalDays(const Flashcard &card, FsrsRating rating,
                            const String &todayKey);

// Rate a card: updates stability/difficulty/due date with FSRS-5,
// persists the state, appends to the review log, and counts it
// toward today's goal. Returns the new interval and due date.
FsrsResult fsrsReview(const Flashcard &card, FsrsRating rating,
                      const String &todayKey);

// Cards rated on the given day (ambient / Flashcards goal counter).
int fsrsReviewedOn(const String &todayKey);

// "<1d" / "1d" / "16d" / "~2mo" label for a rating button.
String fsrsIntervalLabel(int intervalDays);

// JSON payload of all card states + the recent review log, for the
// hosted-page sync. TODO (server side, like the Spotify relay):
// nothing in this repo receives it yet — see fsrsPostSync().
String fsrsSyncPayloadJson(const String &todayKey);

// POST fsrsSyncPayloadJson() to HOSTED_BASE_URL + "/flashcard-ratings".
// Returns false without sending while HOSTED_BASE_URL is still the
// example.com placeholder. Server side is TODO.
bool fsrsPostSync(const String &todayKey);

}  // namespace eink
