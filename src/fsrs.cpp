//
// fsrs.cpp — FSRS-5 spaced repetition + review log + sync payload.
//
// FSRS-5, published default parameters, desired retention 0.90.
// Formulas (G = rating 1..4, S = stability days, D = difficulty
// 1..10, R = retrievability, t = elapsed days since last review):
//
//   R(t, S)   = (1 + FACTOR * t / S) ^ DECAY
//               FACTOR = 19/81, DECAY = -0.5
//   interval  = S / FACTOR * (retention^(1/DECAY) - 1)
//               (at retention 0.90 this is ~S days; capped 1..365,
//               no interval fuzz — deterministic on device)
//   S0(G)     = w[G-1]                                  (new card)
//   D0(G)     = w[4] - exp(w[5] * (G-1)) + 1, clamped 1..10
//   D'        = mean-revert toward D0(Easy) of
//               D - w[6]*(G-3) * (10-D)/9                 (linear damping)
//   S'_recall = S * (1 + exp(w[8]) * (11-D) * S^-w[9]
//                    * (exp(w[10]*(1-R)) - 1)
//                    * (G==Hard ? w[15] : 1) * (G==Easy ? w[16] : 1))
//   S'_forget = min( w[11] * D^-w[12] * ((S+1)^w[13] - 1)
//                    * exp(w[14]*(1-R)),
//                    S / exp(w[17]*w[18]) )              (Again, review)
//   S'_short  = S * exp(w[17] * (G - 3 + w[18]))         (same-day review;
//               never shrinks S for Good/Easy)
//
// Day-granularity adaptation (documented, not faked): the device
// clock here is a date key, so learning/relearning steps are
// "again today" instead of Anki's minute steps. Again always sets
// interval 0 and the card stays in today's queue; the next rating
// that same day uses S'_short, then graduates to a day interval.
// New-card Hard/Good/Easy graduate straight to review with the
// FSRS interval (1d / ~3d / ~16d at the defaults).
//

#include "fsrs.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <SD.h>
#include <math.h>

#include "config.h"
#include "store.h"
#include "timeutil.h"

namespace eink {

namespace {

// FSRS-5 default weights (open-spaced-repetition).
const float W[19] = {0.40255f, 1.18385f, 3.17300f, 15.69105f, 7.19490f,
                     0.53450f, 1.46040f, 0.00460f, 1.54575f, 0.11920f,
                     1.01925f, 1.93950f, 0.11000f, 0.29605f, 2.26980f,
                     0.23150f, 2.98980f, 0.51655f, 0.66210f};
const float FACTOR = 19.0f / 81.0f;
const float DECAY = -0.5f;
const float DESIRED_RETENTION = 0.90f;
const int MAX_INTERVAL_DAYS = 365;
const size_t MAX_LOG_ENTRIES = 500;
const char *FSRS_SD_PATH = "/fsrs.json";
const char *FSRS_NVS_KEY = "fsrs";

String s_todayKey;
bool s_loaded = false;
std::vector<FsrsCardState> s_states;

struct LogEntry {
  String id;
  String deck;
  uint8_t rating = 0;
  String dateKey;
  int intervalDays = 0;
};
std::vector<LogEntry> s_log;

struct DayCount {
  String dateKey;
  int count = 0;
};
std::vector<DayCount> s_daily;

float clampf(float v, float lo, float hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

// ------------------------------------------------------------- persistence
String serializeAll() {
  JsonDocument doc;
  JsonArray cards = doc["cards"].to<JsonArray>();
  for (const auto &s : s_states) {
    JsonObject o = cards.add<JsonObject>();
    o["deck"] = s.deck;
    o["front"] = s.front;
    o["s"] = s.stability;
    o["d"] = s.difficulty;
    o["due"] = s.dueKey;
    o["last"] = s.lastReviewKey;
    o["reps"] = s.reps;
    o["lapses"] = s.lapses;
    o["state"] = s.state;
  }
  JsonArray log = doc["log"].to<JsonArray>();
  for (const auto &e : s_log) {
    JsonObject o = log.add<JsonObject>();
    o["id"] = e.id;
    o["deck"] = e.deck;
    o["rating"] = e.rating;
    o["date"] = e.dateKey;
    o["interval"] = e.intervalDays;
  }
  JsonObject daily = doc["daily"].to<JsonObject>();
  for (const auto &d : s_daily) daily[d.dateKey] = d.count;
  String out;
  serializeJson(doc, out);
  return out;
}

void saveAll() {
  String raw = serializeAll();
  if (Store::sdAvailable()) {
    File f = SD.open(FSRS_SD_PATH, FILE_WRITE);
    if (f) {
      f.print(raw);
      f.close();
      return;
    }
  }
  // NVS fallback. Fine for class-sized decks; an SD card is the
  // better home once the state file grows (see README).
  Store::saveJson(FSRS_NVS_KEY, raw);
}

void ensureLoaded() {
  if (s_loaded) return;
  s_loaded = true;
  String raw;
  if (Store::sdAvailable()) {
    File f = SD.open(FSRS_SD_PATH, FILE_READ);
    if (f) {
      raw = f.readString();
      f.close();
    }
  }
  if (raw.length() == 0) raw = Store::loadJson(FSRS_NVS_KEY, "");
  if (raw.length() == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return;  // corrupt: start fresh
  for (JsonObject o : doc["cards"].as<JsonArray>()) {
    FsrsCardState s;
    s.deck = o["deck"] | "";
    s.front = o["front"] | "";
    s.stability = o["s"] | 0.0f;
    s.difficulty = o["d"] | 0.0f;
    s.dueKey = o["due"] | "";
    s.lastReviewKey = o["last"] | "";
    s.reps = o["reps"] | 0;
    s.lapses = o["lapses"] | 0;
    s.state = o["state"] | 0;
    s.isNew = false;
    if (s.front.length() > 0) s_states.push_back(s);
  }
  for (JsonObject o : doc["log"].as<JsonArray>()) {
    LogEntry e;
    e.id = o["id"] | "";
    e.deck = o["deck"] | "";
    e.rating = o["rating"] | 0;
    e.dateKey = o["date"] | "";
    e.intervalDays = o["interval"] | 0;
    if (e.id.length() > 0) s_log.push_back(e);
  }
  for (JsonPair kv : doc["daily"].as<JsonObject>()) {
    DayCount d;
    d.dateKey = kv.key().c_str();
    d.count = kv.value().as<int>();
    if (d.dateKey.length() > 0) s_daily.push_back(d);
  }
}

int findState(const String &deck, const String &front) {
  ensureLoaded();
  for (size_t i = 0; i < s_states.size(); i++) {
    if (s_states[i].deck == deck && s_states[i].front == front) return (int)i;
  }
  return -1;
}

// ------------------------------------------------------------- FSRS math
float initialStability(int g) { return W[g - 1]; }

float initialDifficulty(int g) {
  return clampf(W[4] - expf(W[5] * (float)(g - 1)) + 1.0f, 1.0f, 10.0f);
}

float retrievability(float elapsedDays, float stability) {
  if (stability <= 0.0f) return 0.0f;
  return powf(1.0f + FACTOR * elapsedDays / stability, DECAY);
}

int intervalForStability(float stability) {
  float days = stability / FACTOR *
               (powf(DESIRED_RETENTION, 1.0f / DECAY) - 1.0f);
  int interval = (int)lroundf(days);
  if (interval < 1) interval = 1;
  if (interval > MAX_INTERVAL_DAYS) interval = MAX_INTERVAL_DAYS;
  return interval;
}

float nextDifficulty(float difficulty, int g) {
  float delta = -W[6] * (float)(g - 3);
  float damped = difficulty + delta * (10.0f - difficulty) / 9.0f;
  float reverted = W[7] * initialDifficulty(4) + (1.0f - W[7]) * damped;
  return clampf(reverted, 1.0f, 10.0f);
}

float recallStability(float difficulty, float stability, float r, int g) {
  float hardPenalty = (g == 2) ? W[15] : 1.0f;
  float easyBonus = (g == 4) ? W[16] : 1.0f;
  float factor = 1.0f + expf(W[8]) * (11.0f - difficulty) *
                            powf(stability, -W[9]) *
                            (expf(W[10] * (1.0f - r)) - 1.0f) *
                            hardPenalty * easyBonus;
  return stability * factor;
}

float forgetStability(float difficulty, float stability, float r) {
  float sForget = W[11] * powf(difficulty, -W[12]) *
                  (powf(stability + 1.0f, W[13]) - 1.0f) *
                  expf(W[14] * (1.0f - r));
  float cap = stability / expf(W[17] * W[18]);
  return sForget < cap ? sForget : cap;
}

float shortTermStability(float stability, int g) {
  float sinc = expf(W[17] * ((float)g - 3.0f + W[18]));
  if (g >= 3 && sinc < 1.0f) sinc = 1.0f;  // Good/Easy never shrink S
  return stability * sinc;
}

// One FSRS step. Pure math: takes the old state, returns the new
// state + interval. fsrsReview() persists; preview discards.
FsrsCardState computeNext(const FsrsCardState &old, FsrsRating rating,
                          const String &todayKey, int &intervalOut) {
  int g = (int)rating;
  FsrsCardState next = old;
  next.isNew = false;
  next.reps = old.reps + 1;
  next.lastReviewKey = todayKey;

  if (old.isNew || old.reps == 0) {
    next.stability = initialStability(g);
    next.difficulty = initialDifficulty(g);
    if (g == 1) {  // Again on a new card: relearn today, not a lapse
      next.state = 1;
      intervalOut = 0;
    } else {
      next.state = 2;
      intervalOut = intervalForStability(next.stability);
    }
  } else {
    int elapsed = daysBetweenKeys(old.lastReviewKey, todayKey);
    if (elapsed < 0) elapsed = 0;
    float r = retrievability((float)elapsed, old.stability);
    next.difficulty = nextDifficulty(old.difficulty, g);
    if (elapsed == 0) {
      // Same-day review (relearning step, or studying ahead).
      next.stability = shortTermStability(old.stability, g);
      if (g == 1) {
        next.state = 1;
        intervalOut = 0;
      } else {
        next.state = 2;
        intervalOut = intervalForStability(next.stability);
      }
    } else if (g == 1) {
      // Lapse: forgot a graduated card. Relearn today; the next
      // same-day rating graduates it with the short-term stability.
      next.stability = forgetStability(next.difficulty, old.stability, r);
      next.state = 1;
      if (old.state == 2) next.lapses = old.lapses + 1;
      intervalOut = 0;
    } else {
      next.stability =
          recallStability(next.difficulty, old.stability, r, g);
      next.state = 2;
      intervalOut = intervalForStability(next.stability);
    }
  }

  next.stability = clampf(next.stability, 0.01f, (float)MAX_INTERVAL_DAYS);
  next.dueKey = addDays(todayKey, intervalOut);
  return next;
}

}  // namespace

// ------------------------------------------------------------------ API
void fsrsInit(const String &todayKey) {
  s_todayKey = todayKey;
  ensureLoaded();
}

String fsrsCardId(const String &deck, const String &front) {
  // FNV-1a 32-bit over "deck\nfront", as 8 hex chars.
  uint32_t hash = 2166136261u;
  auto mix = [&hash](const String &s) {
    for (size_t i = 0; i < s.length(); i++) {
      hash ^= (uint8_t)s[i];
      hash *= 16777619u;
    }
  };
  mix(deck);
  hash ^= (uint8_t)'\n';
  hash *= 16777619u;
  mix(front);
  char buf[9];
  snprintf(buf, sizeof(buf), "%08x", (unsigned)hash);
  return String(buf);
}

FsrsCardState fsrsStateFor(const Flashcard &card) {
  int idx = findState(card.deck, card.front);
  if (idx >= 0) return s_states[idx];
  FsrsCardState fresh;
  fresh.deck = card.deck;
  fresh.front = card.front;
  fresh.isNew = true;
  return fresh;
}

bool fsrsIsDue(const Flashcard &card, const String &todayKey) {
  FsrsCardState s = fsrsStateFor(card);
  if (s.isNew) return true;
  return compareDateKeys(s.dueKey, todayKey) <= 0;
}

int fsrsDueCount(const std::vector<Flashcard> &cards, const String &todayKey,
                 const String &deckFilter) {
  int n = 0;
  for (const auto &c : cards) {
    if (deckFilter.length() > 0 && c.deck != deckFilter) continue;
    if (fsrsIsDue(c, todayKey)) n++;
  }
  return n;
}

int fsrsNewCount(const std::vector<Flashcard> &cards, const String &deckFilter) {
  int n = 0;
  for (const auto &c : cards) {
    if (deckFilter.length() > 0 && c.deck != deckFilter) continue;
    if (fsrsStateFor(c).isNew) n++;
  }
  return n;
}

int fsrsNextDueIndex(const std::vector<Flashcard> &cards, const String &todayKey,
                     const String &deckFilter, const String &excludeId) {
  int best = -1;
  String bestDue;
  int firstNew = -1;
  int excludedFallback = -1;
  for (size_t i = 0; i < cards.size(); i++) {
    const Flashcard &c = cards[i];
    if (deckFilter.length() > 0 && c.deck != deckFilter) continue;
    if (!fsrsIsDue(c, todayKey)) continue;
    bool excluded =
        excludeId.length() > 0 && fsrsCardId(c.deck, c.front) == excludeId;
    if (excluded) {
      if (excludedFallback < 0) excludedFallback = (int)i;
      continue;
    }
    FsrsCardState s = fsrsStateFor(c);
    if (s.isNew) {
      if (firstNew < 0) firstNew = (int)i;
    } else if (best < 0 || compareDateKeys(s.dueKey, bestDue) < 0) {
      best = (int)i;
      bestDue = s.dueKey;
    }
  }
  if (best >= 0) return best;
  if (firstNew >= 0) return firstNew;
  return excludedFallback;  // only the just-rated card is due: repeat it
}

int fsrsPreviewIntervalDays(const Flashcard &card, FsrsRating rating,
                            const String &todayKey) {
  int interval = 0;
  computeNext(fsrsStateFor(card), rating, todayKey, interval);
  return interval;
}

FsrsResult fsrsReview(const Flashcard &card, FsrsRating rating,
                      const String &todayKey) {
  int interval = 0;
  FsrsCardState next = computeNext(fsrsStateFor(card), rating, todayKey, interval);
  int idx = findState(card.deck, card.front);
  if (idx >= 0) {
    s_states[idx] = next;
  } else {
    s_states.push_back(next);
  }

  LogEntry e;
  e.id = fsrsCardId(card.deck, card.front);
  e.deck = card.deck;
  e.rating = (uint8_t)rating;
  e.dateKey = todayKey;
  e.intervalDays = interval;
  s_log.push_back(e);
  while (s_log.size() > MAX_LOG_ENTRIES) s_log.erase(s_log.begin());

  bool counted = false;
  for (auto &d : s_daily) {
    if (d.dateKey == todayKey) {
      d.count++;
      counted = true;
      break;
    }
  }
  if (!counted) {
    DayCount dc;
    dc.dateKey = todayKey;
    dc.count = 1;
    s_daily.push_back(dc);
  }

  saveAll();

  FsrsResult result;
  result.intervalDays = interval;
  result.dueKey = next.dueKey;
  result.stability = next.stability;
  result.difficulty = next.difficulty;
  return result;
}

int fsrsReviewedOn(const String &todayKey) {
  ensureLoaded();
  for (const auto &d : s_daily) {
    if (d.dateKey == todayKey) return d.count;
  }
  return 0;
}

String fsrsIntervalLabel(int intervalDays) {
  if (intervalDays <= 0) return "<1d";
  if (intervalDays < 30) return String(intervalDays) + "d";
  float months = (float)intervalDays / 30.0f;
  char buf[12];
  snprintf(buf, sizeof(buf), "~%.1fmo", (double)months);
  return String(buf);
}

String fsrsSyncPayloadJson(const String &todayKey) {
  ensureLoaded();
  JsonDocument doc;
  doc["generated_at"] = todayKey;
  doc["reviewed_today"] = fsrsReviewedOn(todayKey);
  JsonArray cards = doc["cards"].to<JsonArray>();
  for (const auto &s : s_states) {
    JsonObject o = cards.add<JsonObject>();
    o["id"] = fsrsCardId(s.deck, s.front);
    o["deck"] = s.deck;
    o["front"] = s.front;
    o["stability"] = s.stability;
    o["difficulty"] = s.difficulty;
    o["due"] = s.dueKey;
    o["last_review"] = s.lastReviewKey;
    o["reps"] = s.reps;
    o["lapses"] = s.lapses;
    o["state"] = s.state;
  }
  JsonArray log = doc["log"].to<JsonArray>();
  for (const auto &e : s_log) {
    JsonObject o = log.add<JsonObject>();
    o["id"] = e.id;
    o["deck"] = e.deck;
    o["rating"] = e.rating;  // 1 Again, 2 Hard, 3 Good, 4 Easy
    o["date"] = e.dateKey;
    o["interval_days"] = e.intervalDays;
  }
  String out;
  serializeJson(doc, out);
  return out;
}

bool fsrsPostSync(const String &todayKey) {
  // TODO (server side, like the Spotify relay): an endpoint at
  // HOSTED_BASE_URL/flashcard-ratings that accepts this payload and
  // folds the ratings into the hosted data / Notion decks. Until it
  // exists the ratings live on-device (SD/NVS) and this POST is a
  // no-op while the hosted URL is still the placeholder.
  String base = HOSTED_BASE_URL;
  if (base.indexOf("example.com") >= 0) return false;
  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.begin(base + "/flashcard-ratings");
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(fsrsSyncPayloadJson(todayKey));
  http.end();
  return code >= 200 && code < 300;
}

}  // namespace eink
