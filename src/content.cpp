// content.cpp — Morning Digest, News, Homework, Flashcards, Habits.
//
// Drawing only through Ui:: (Serial-logging stubs for now). No
// display.* / GxEPD2 calls. Per-screen hit lists are static state
// here; every draw rebuilds its screen's list. Full refresh every
// FULL_REFRESH_EVERY_N_TURNS redraws (shared counter across screens).

#include "content.h"

#include <ArduinoJson.h>

#include "config.h"
#include "store.h"
#include "timeutil.h"
#include "ui.h"

namespace eink {

namespace {

using Ui::CONTENT_H;
using Ui::CONTENT_Y;
using Ui::H;
using Ui::NAV_BAR_H;
using Ui::W;

const int16_t MARGIN = 12;
const int16_t CONTENT_W = W - 2 * MARGIN;          // 516
const int16_t CONTENT_BOTTOM = CONTENT_Y + CONTENT_H - 8;  // keep clear of nav bar
const int16_t BODY_Y = CONTENT_Y + 52;             // below Ui::header()

// ------------------------------------------------------------------ state
String s_todayKey;
uint8_t s_drawCount = 0;
bool s_nextFull = false;

// Digest: index of the class whose recap is expanded, -1 = none.
int s_digestRecapIdx = -1;

// Flashcards: "" = deck picker; otherwise the selected deck name.
String s_flashDeck;
std::vector<int> s_flashQueue;  // indices into the cards vector, this round
int s_flashPos = 0;
bool s_flashFlipped = false;
bool s_flashDone = false;
int s_flashTotal = 0;      // cards in the round when it started
int s_flashDoneCount = 0;  // Got-it cards so far this round

// ------------------------------------------------------------------ hits
struct Hit {
  int16_t x, y, w, h;
  uint8_t kind;  // per-screen meaning, see each tap handler
  int index;
  String id;  // deck name / habit key where an index is not enough
};

bool hitContains(const Hit &r, int16_t x, int16_t y) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

std::vector<Hit> g_digestHits;
std::vector<Hit> g_newsHits;
std::vector<Hit> g_flashHits;
std::vector<Hit> g_habitHits;

// ------------------------------------------------------- screen framing
bool beginScreen(const String &timeStr, uint8_t batteryPct, bool wifiConnected, const String &title) {
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header(title);
  s_drawCount++;
  s_nextFull = (s_drawCount % FULL_REFRESH_EVERY_N_TURNS) == 0;
  return s_nextFull;
}

void endScreen() { Ui::refresh(s_nextFull); }

// Section heading: bold title + rule, returns y below it.
int16_t sectionHeader(int16_t y, const String &title) {
  Ui::text(MARGIN, y, title, 2, true);
  Ui::hline(MARGIN, y + 26, CONTENT_W);
  return y + 34;
}

// Draw s wrapped to width w (at most maxLines lines); returns lines used.
int drawWrapped(int16_t x, int16_t y, int16_t w, const String &s, uint8_t size, int maxLines) {
  String lines[6];
  int n = Ui::wrapLines(s, w, size, lines, maxLines);
  for (int i = 0; i < n; i++) Ui::text(x, y + i * (8 * size + 4), lines[i], size);
  return n;
}

// ------------------------------------------------- PHONE flag persistence
// Stored as Store::saveJson("news_phone", ["headline", ...]).
std::vector<String> loadPhoneHeadlines() {
  std::vector<String> out;
  String raw = Store::loadJson("news_phone", "[]");
  JsonDocument doc;
  if (deserializeJson(doc, raw)) return out;
  for (JsonVariant v : doc.as<JsonArray>()) {
    String h = v.as<String>();
    if (h.length() > 0) out.push_back(h);
  }
  return out;
}

void savePhoneHeadlines(const std::vector<String> &headlines) {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const auto &h : headlines) arr.add(h);
  String out;
  serializeJson(doc, out);
  Store::saveJson("news_phone", out);
}

bool isPhoneMarked(const String &headline) {
  std::vector<String> marked = loadPhoneHeadlines();
  for (const auto &h : marked) {
    if (h == headline) return true;
  }
  return false;
}

// Toggle one item's PHONE flag and persist the marked-headline set.
// The stored set wins over a stale in-memory flag, and headlines not
// in this vector are preserved (they may belong to yesterday's news).
void togglePhone(NewsItem &item) {
  bool now = !(item.phone || isPhoneMarked(item.headline));
  item.phone = now;
  std::vector<String> marked = loadPhoneHeadlines();
  std::vector<String> kept;
  for (const auto &h : marked) {
    if (h != item.headline) kept.push_back(h);
  }
  if (now) kept.push_back(item.headline);
  savePhoneHeadlines(kept);
}

int countPhoneMarked(const std::vector<NewsItem> &news) {
  int n = 0;
  for (const auto &item : news) {
    if (item.phone || isPhoneMarked(item.headline)) n++;
  }
  return n;
}

String phoneStar(const NewsItem &item) {
  return (item.phone || isPhoneMarked(item.headline)) ? String("\xE2\x98\x85 PHONE")  // ★
                                                      : String("\xE2\x98\x86 PHONE");  // ☆
}

// Draw one news row at y (headline + 1-line summary + PHONE star).
// Returns the row height used, or 0 if there is no room left.
int16_t drawNewsRow(int16_t y, const NewsItem &item) {
  if (y + 48 > CONTENT_BOTTOM) return 0;
  String lines[2];
  int hn = Ui::wrapLines(item.headline, CONTENT_W - 96, 2, lines, 2);
  int16_t h = (int16_t)(hn * 20 + 30 + 12);
  if (y + h > CONTENT_BOTTOM) return 0;
  for (int i = 0; i < hn; i++) Ui::text(MARGIN, y + i * 20, lines[i], 2, true);
  Ui::text(MARGIN + CONTENT_W - 96, y, phoneStar(item), 1, item.phone || isPhoneMarked(item.headline));
  if (item.summary.length() > 0) {
    String slines[2];
    int sn = Ui::wrapLines(item.summary, CONTENT_W, 1, slines, 2);
    for (int i = 0; i < sn; i++) Ui::text(MARGIN, y + hn * 20 + 2 + i * 14, slines[i], 1);
    h = (int16_t)(hn * 20 + sn * 14 + 14);
  }
  Ui::hline(MARGIN, y + h - 4, CONTENT_W);
  return h;
}

}  // namespace

// ------------------------------------------------------------------ init
void contentInit(const String &todayKey) {
  s_todayKey = todayKey;
  s_drawCount = 0;
  s_digestRecapIdx = -1;
  s_flashDeck = "";
  s_flashQueue.clear();
  s_flashPos = 0;
  s_flashFlipped = false;
  s_flashDone = false;
  s_flashTotal = 0;
  s_flashDoneCount = 0;
  g_digestHits.clear();
  g_newsHits.clear();
  g_flashHits.clear();
  g_habitHits.clear();
}

// ----------------------------------------------------------------- Digest
void digestDraw(const HostedData &data, const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  beginScreen(timeStr, batteryPct, wifiConnected, "Morning Digest");
  g_digestHits.clear();
  int16_t y = BODY_Y;

  // --- Classes (locked first) -------------------------------------------
  y = sectionHeader(y, "Classes");
  if (data.digest.classes.empty()) {
    Ui::text(MARGIN, y, "No classes today", 2);
    y += 30;
  }
  for (size_t i = 0; i < data.digest.classes.size(); i++) {
    const CalendarEvent &ev = data.digest.classes[i];
    if (y + 54 > CONTENT_BOTTOM) break;
    DateParts p;
    parseIso(ev.startIso, p);
    String when = p.valid ? time12h(p.hour, p.minute) : String("");
    Ui::text(MARGIN, y, when, 2, true);
    Ui::text(MARGIN + 92, y, ev.title, 2, true);
    String room = ev.room.length() > 0 ? ev.room : String("No room");
    if (ev.recap.length() > 0) room += "  - tap for recap";
    Ui::text(MARGIN, y + 24, room, 1);
    Ui::hline(MARGIN, y + 46, CONTENT_W);
    g_digestHits.push_back(Hit{MARGIN, y, CONTENT_W, 48, 0, (int)i, ""});
    y += 54;
    // Expanded recap, if this class was tapped.
    if ((int)i == s_digestRecapIdx && ev.recap.length() > 0) {
      int16_t ry = y;
      Ui::rect(MARGIN, ry, CONTENT_W, 4, true);
      int n = drawWrapped(MARGIN + 8, ry + 10, CONTENT_W - 16, ev.recap, 1, 6);
      int16_t rh = (int16_t)(n * 12 + 20);
      if (ry + rh > CONTENT_BOTTOM) rh = CONTENT_BOTTOM - ry;
      Ui::rect(MARGIN, ry, CONTENT_W, rh, false);
      y += rh + 8;
    }
  }

  // --- Homework ----------------------------------------------------------
  if (y + 40 < CONTENT_BOTTOM) {
    y = sectionHeader(y, "Homework");
    if (data.digest.homework.empty()) {
      Ui::text(MARGIN, y, "Nothing due", 2);
      y += 30;
    }
  }
  for (size_t i = 0; i < data.digest.homework.size(); i++) {
    const HomeworkItem &hw = data.digest.homework[i];
    if (y + 48 > CONTENT_BOTTOM) break;
    Ui::text(MARGIN, y, hw.title, 2, true);
    DateParts p;
    parseIso(hw.dueIso, p);
    String due = String("Due ") + (p.valid ? shortDate(p) + " " + time12h(p.hour, p.minute) : hw.dueIso);
    Ui::text(MARGIN, y + 24, hw.course + "  -  " + due, 1);
    Ui::hline(MARGIN, y + 44, CONTENT_W);
    y += 50;
  }

  // --- News ---------------------------------------------------------------
  if (y + 40 < CONTENT_BOTTOM) {
    y = sectionHeader(y, "News");
    if (data.digest.news.empty()) {
      Ui::text(MARGIN, y, "No news yet", 2);
      y += 30;
    }
  }
  for (size_t i = 0; i < data.digest.news.size(); i++) {
    const NewsItem &item = data.digest.news[i];
    int16_t h = drawNewsRow(y, item);
    if (h == 0) break;
    g_digestHits.push_back(Hit{MARGIN, y, CONTENT_W, h, 1, (int)i, ""});
    y += h;
  }

  Ui::footerHint("Tap a class for its recap - tap news to save for phone");
  endScreen();
}

bool digestTap(int16_t x, int16_t y, HostedData &data) {
  for (const auto &hit : g_digestHits) {
    if (!hitContains(hit, x, y)) continue;
    if (hit.kind == 0) {  // class row: show recap if present
      const CalendarEvent &ev = data.digest.classes[hit.index];
      if (ev.recap.length() == 0) return false;
      s_digestRecapIdx = (s_digestRecapIdx == hit.index) ? -1 : hit.index;
      return true;
    }
    if (hit.kind == 1) {  // news row: toggle PHONE, same as News app
      togglePhone(data.digest.news[hit.index]);
      return true;
    }
  }
  return false;
}

// ------------------------------------------------------------------- News
void newsDraw(const std::vector<NewsItem> &news, const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  beginScreen(timeStr, batteryPct, wifiConnected, "News");
  g_newsHits.clear();
  int16_t y = BODY_Y;
  Ui::text(MARGIN, y, String(countPhoneMarked(news)) + " marked for phone", 2, true);
  Ui::text(MARGIN, y + 22, "Ground News - Last 24 hours", 1);
  y += 48;
  if (news.empty()) {
    Ui::textCentered(MARGIN, y + 60, CONTENT_W, "No news in the last 24 hours", 2);
    Ui::textCentered(MARGIN, y + 92, CONTENT_W, "Check back after the morning fetch", 1);
  }
  for (size_t i = 0; i < news.size(); i++) {
    int16_t h = drawNewsRow(y, news[i]);
    if (h == 0) break;
    g_newsHits.push_back(Hit{MARGIN, y, CONTENT_W, h, 0, (int)i, ""});
    y += h;
  }
  Ui::footerHint("Tap a headline to mark it for your phone");
  endScreen();
}

bool newsTap(int16_t x, int16_t y, std::vector<NewsItem> &news) {
  for (const auto &hit : g_newsHits) {
    if (!hitContains(hit, x, y)) continue;
    togglePhone(news[hit.index]);  // persists via Store "news_phone"
    return true;
  }
  return false;
}

// --------------------------------------------------------------- Homework
void homeworkDraw(const std::vector<HomeworkItem> &items, const String &todayKey, const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  beginScreen(timeStr, batteryPct, wifiConnected, "Homework");
  // Copy + sort earliest first; the caller's order is untouched.
  std::vector<HomeworkItem> sorted = items;
  sortHomeworkByDueDate(sorted);
  String tomorrowKey = addDays(todayKey, 1);
  int16_t y = BODY_Y;
  if (sorted.empty()) {
    Ui::textCentered(MARGIN, y + 60, CONTENT_W, "No homework due - nice.", 2);
  }
  String currentGroup = "";
  for (size_t i = 0; i < sorted.size(); i++) {
    const HomeworkItem &hw = sorted[i];
    String key = dateKey(hw.dueIso);
    String group;
    if (key == todayKey) group = "Today";
    else if (key == tomorrowKey) group = "Tomorrow";
    else {
      DateParts p;
      group = parseIso(hw.dueIso, p) ? shortDate(p) : key;
    }
    if (group != currentGroup) {
      if (y + 40 > CONTENT_BOTTOM) break;
      currentGroup = group;
      y = sectionHeader(y, group);
    }
    if (y + 48 > CONTENT_BOTTOM) break;
    Ui::text(MARGIN, y, hw.title, 2, true);
    DateParts p;
    parseIso(hw.dueIso, p);
    String due = p.valid ? time12h(p.hour, p.minute) : String("");
    Ui::text(MARGIN, y + 24, hw.course + "  -  due " + due, 1);
    Ui::hline(MARGIN, y + 44, CONTENT_W);
    y += 50;
  }
  Ui::footerHint("Homework - replaces the old Homework Tracker");
  endScreen();
}

// ------------------------------------------------------------- Flashcards
namespace {

// Deck names in first-seen order, with card counts.
void listDecks(const std::vector<Flashcard> &cards, std::vector<String> &names, std::vector<int> &counts) {
  for (const auto &c : cards) {
    int found = -1;
    for (size_t i = 0; i < names.size(); i++) {
      if (names[i] == c.deck) { found = (int)i; break; }
    }
    if (found < 0) {
      names.push_back(c.deck);
      counts.push_back(1);
    } else {
      counts[found]++;
    }
  }
}

void buildFlashQueue(const std::vector<Flashcard> &cards, const Settings &settings) {
  s_flashQueue.clear();
  for (size_t i = 0; i < cards.size(); i++) {
    if (cards[i].deck == s_flashDeck) s_flashQueue.push_back((int)i);
  }
  if (settings.flashcardMode == 0) {  // Shuffle
    for (int i = (int)s_flashQueue.size() - 1; i > 0; i--) {
      int j = random(0, i + 1);
      int tmp = s_flashQueue[i];
      s_flashQueue[i] = s_flashQueue[j];
      s_flashQueue[j] = tmp;
    }
  }
  // Mode 1 (In Order) keeps the hosted order.
  s_flashPos = 0;
  s_flashFlipped = false;
  s_flashDone = s_flashQueue.empty();
  s_flashTotal = (int)s_flashQueue.size();
  s_flashDoneCount = 0;
}

}  // namespace

void flashcardsDraw(const std::vector<Flashcard> &cards, const Settings &settings, const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  beginScreen(timeStr, batteryPct, wifiConnected, "Flashcards");
  g_flashHits.clear();
  int16_t y = BODY_Y;

  // Mode toggle, shown on both picker and card view.
  String modeLabel = settings.flashcardMode == 0 ? "Mode: Shuffle" : "Mode: In Order";
  Ui::button(MARGIN, y, 220, 44, modeLabel, settings.flashcardMode == 1);
  g_flashHits.push_back(Hit{MARGIN, y, 220, 44, 4, 0, ""});
  y += 58;

  if (s_flashDeck.length() == 0) {
    // --- Deck picker: one row per deck with its card count. -------------
    std::vector<String> names;
    std::vector<int> counts;
    listDecks(cards, names, counts);
    if (names.empty()) {
      Ui::textCentered(MARGIN, y + 60, CONTENT_W, "No flashcards yet", 2);
      Ui::textCentered(MARGIN, y + 92, CONTENT_W, "Add decks in Notion", 1);
    }
    for (size_t i = 0; i < names.size(); i++) {
      if (y + 56 > CONTENT_BOTTOM) break;
      Ui::rect(MARGIN, y, CONTENT_W, 50, false);
      Ui::text(MARGIN + 12, y + 6, names[i], 2, true);
      Ui::text(MARGIN + 12, y + 28, String(counts[i]) + (counts[i] == 1 ? " card" : " cards"), 1);
      g_flashHits.push_back(Hit{MARGIN, y, CONTENT_W, 50, 0, (int)i, names[i]});
      y += 58;
    }
    Ui::footerHint("Tap a deck to start - tap Mode to switch Shuffle / In Order");
    endScreen();
    return;
  }

  // --- Card view ---------------------------------------------------------
  if (s_flashQueue.empty() && !s_flashDone) buildFlashQueue(cards, settings);
  Ui::text(MARGIN, y, s_flashDeck, 2, true);
  Ui::button(W - MARGIN - 140, y - 6, 140, 40, "All decks");
  g_flashHits.push_back(Hit{W - MARGIN - 140, y - 6, 140, 40, 6, 0, ""});
  y += 40;

  if (s_flashDone || s_flashQueue.empty()) {
    Ui::textCentered(MARGIN, y + 80, CONTENT_W, "Round done", 3, true);
    Ui::textCentered(MARGIN, y + 130, CONTENT_W,
                     String("You finished all ") + String(s_flashTotal) + " cards", 2);
    Ui::button(W / 2 - 110, y + 180, 220, 52, "Restart");
    g_flashHits.push_back(Hit{W / 2 - 110, y + 180, 220, 52, 5, 0, ""});
    Ui::footerHint("Tap Restart to run the deck again");
    endScreen();
    return;
  }

  // Progress "3 / 12".
  int shown = s_flashDoneCount + 1;
  if (shown > s_flashTotal) shown = s_flashTotal;
  Ui::text(MARGIN, y, String(shown) + " / " + String(s_flashTotal), 2, true);
  Ui::progressBar(MARGIN + 120, y + 4, CONTENT_W - 120, 16,
                  s_flashTotal > 0 ? (float)s_flashDoneCount / (float)s_flashTotal : 0.0f);
  y += 36;

  // Card: tap to flip.
  const int16_t cardY = y;
  const int16_t cardH = 380;
  Ui::rect(MARGIN, cardY, CONTENT_W, cardH, false);
  const Flashcard &card = cards[s_flashQueue[s_flashPos]];
  if (!s_flashFlipped) {
    Ui::textCentered(MARGIN, cardY + 16, CONTENT_W, "FRONT - tap to flip", 1);
    String lines[8];
    int n = Ui::wrapLines(card.front, CONTENT_W - 48, 2, lines, 8);
    for (int i = 0; i < n; i++) {
      Ui::textCentered(MARGIN, cardY + 90 + i * 24, CONTENT_W, lines[i], 2, true);
    }
  } else {
    Ui::textCentered(MARGIN, cardY + 16, CONTENT_W, "BACK - tap to flip", 1);
    String lines[8];
    int n = Ui::wrapLines(card.back, CONTENT_W - 48, 2, lines, 8);
    for (int i = 0; i < n; i++) {
      Ui::textCentered(MARGIN, cardY + 70 + i * 24, CONTENT_W, lines[i], 2, true);
    }
    if (card.trick.length() > 0) {
      int16_t ty = cardY + 70 + n * 24 + 16;
      Ui::hline(MARGIN + 24, ty - 8, CONTENT_W - 48);
      Ui::textCentered(MARGIN, ty, CONTENT_W, "Memory trick:", 1, true);
      drawWrapped(MARGIN + 24, ty + 20, CONTENT_W - 48, card.trick, 1, 4);
    }
  }
  g_flashHits.push_back(Hit{MARGIN, cardY, CONTENT_W, cardH, 1, 0, ""});
  y = cardY + cardH + 16;

  // Got it / Still learning.
  Ui::button(MARGIN, y, 248, 56, "Got it");
  g_flashHits.push_back(Hit{MARGIN, y, 248, 56, 2, 0, ""});
  Ui::button(MARGIN + 268, y, 248, 56, "Still learning");
  g_flashHits.push_back(Hit{MARGIN + 268, y, 248, 56, 3, 0, ""});
  y += 72;

  Ui::button(W / 2 - 110, y, 220, 52, "Restart");
  g_flashHits.push_back(Hit{W / 2 - 110, y, 220, 52, 5, 0, ""});

  Ui::footerHint("Tap the card to flip - Got it drops it, Still learning recycles it");
  endScreen();
}

bool flashcardsTap(int16_t x, int16_t y, const std::vector<Flashcard> &cards, Settings &settings) {
  for (const auto &hit : g_flashHits) {
    if (!hitContains(hit, x, y)) continue;
    switch (hit.kind) {
      case 0: {  // deck picker row
        s_flashDeck = hit.id;
        buildFlashQueue(cards, settings);
        return true;
      }
      case 1:  // card: flip front/back
        if (!s_flashDone && !s_flashQueue.empty()) {
          s_flashFlipped = !s_flashFlipped;
          return true;
        }
        return false;
      case 2: {  // Got it: drop the card from this round
        if (s_flashDone || s_flashQueue.empty()) return false;
        s_flashQueue.erase(s_flashQueue.begin() + s_flashPos);
        s_flashDoneCount++;
        s_flashFlipped = false;
        if (s_flashPos >= (int)s_flashQueue.size()) s_flashPos = 0;
        if (s_flashQueue.empty()) s_flashDone = true;
        return true;
      }
      case 3: {  // Still learning: recycle it to the end
        if (s_flashDone || s_flashQueue.empty()) return false;
        int cur = s_flashQueue[s_flashPos];
        s_flashQueue.erase(s_flashQueue.begin() + s_flashPos);
        s_flashQueue.push_back(cur);
        s_flashFlipped = false;
        if (s_flashPos >= (int)s_flashQueue.size()) s_flashPos = 0;
        return true;
      }
      case 4:  // mode toggle Shuffle / In Order (persisted)
        settings.flashcardMode = (settings.flashcardMode == 0) ? 1 : 0;
        Store::saveSettings(settings);
        if (s_flashDeck.length() > 0) buildFlashQueue(cards, settings);
        return true;
      case 5:  // Restart the round
        if (s_flashDeck.length() > 0) buildFlashQueue(cards, settings);
        return true;
      case 6:  // back to deck picker
        s_flashDeck = "";
        s_flashQueue.clear();
        s_flashDone = false;
        return true;
    }
  }
  return false;
}

// ------------------------------------------------------------------ Habits
void habitsDraw(const String &todayKey, const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  beginScreen(timeStr, batteryPct, wifiConnected, "Habits");
  g_habitHits.clear();
  static const uint8_t bits[4] = {HABIT_SCRIPTURE, HABIT_WORKOUT, HABIT_RUN, HABIT_READ};
  uint8_t todayBits = Store::loadHabitDay(todayKey);
  int doneToday = 0;
  for (int i = 0; i < 4; i++) {
    if (todayBits & bits[i]) doneToday++;
  }

  int16_t y = BODY_Y;
  Ui::text(MARGIN, y, String(doneToday) + " / 4 done today", 2, true);
  y += 34;

  // Today checklist: tap a row to toggle it.
  for (int i = 0; i < 4; i++) {
    bool checked = (todayBits & bits[i]) != 0;
    Ui::checkbox(MARGIN, y, HABIT_NAMES[i], checked);
    int streak = Store::habitStreak(todayKey, bits[i]);
    Ui::text(W - MARGIN - 150, y + 4, String(streak) + "-day streak", 1);
    g_habitHits.push_back(Hit{MARGIN, y - 4, CONTENT_W, 36, 0, i, ""});
    y += 40;
  }
  y += 8;

  // Mon-Sun week grid: 7 columns x 4 rows, filled square = done.
  y = sectionHeader(y, "This week");
  DateParts p;
  parseIso(todayKey, p);
  int daysSinceMonday = (weekday(p.year, p.month, p.day) + 6) % 7;  // Mon = 0
  String mondayKey = addDays(todayKey, -daysSinceMonday);
  static const char *dayHeads[7] = {"M", "T", "W", "T", "F", "S", "S"};
  const int16_t labelW = 110;
  const int16_t cellW = 52;
  const int16_t cellH = 30;
  for (int d = 0; d < 7; d++) {
    Ui::textCentered(MARGIN + labelW + d * cellW, y, cellW, dayHeads[d], 1, d == daysSinceMonday);
  }
  y += 22;
  int doneCells = 0;
  for (int i = 0; i < 4; i++) {
    Ui::text(MARGIN, y + 4, HABIT_NAMES[i], 1);
    for (int d = 0; d < 7; d++) {
      uint8_t dayBits = Store::loadHabitDay(addDays(mondayKey, d));
      bool done = (dayBits & bits[i]) != 0;
      if (done) doneCells++;
      int16_t cx = MARGIN + labelW + d * cellW + 6;
      Ui::rect(cx, y, cellW - 12, cellH - 8, done);
      if (d == daysSinceMonday) Ui::rect(cx - 2, y - 2, cellW - 8, cellH - 4, false);
    }
    y += cellH + 4;
  }

  int weekPct = (doneCells * 100) / 28;
  Ui::text(MARGIN, y + 8, String("Week: ") + String(weekPct) + "% done (" +
                 String(doneCells) + " / 28)", 2, true);
  Ui::progressBar(MARGIN, y + 38, CONTENT_W, 16, (float)doneCells / 28.0f);

  Ui::footerHint("Tap a habit to check it off for today");
  endScreen();
}

bool habitsTap(int16_t x, int16_t y, const String &todayKey) {
  static const uint8_t bits[4] = {HABIT_SCRIPTURE, HABIT_WORKOUT, HABIT_RUN, HABIT_READ};
  for (const auto &hit : g_habitHits) {
    if (!hitContains(hit, x, y)) continue;
    uint8_t todayBits = Store::loadHabitDay(todayKey);
    todayBits ^= bits[hit.index];  // toggle this habit for today
    Store::saveHabitDay(todayKey, todayBits);
    return true;
  }
  return false;
}

}  // namespace eink
