//
// calendar.cpp — Google Calendar style calendar app.
//
// Day view (default): week strip on top, all-day strip when present,
// hourly timeline 7 AM-10 PM, events sized by real start/end times.
// Classes are solid black, work shifts hatched, other events outlined.
// A NOW line marks the current time on today. Tapping an event opens
// the detail view with the before-class recap; Back returns to day view.
// Week view: 7 columns, events stacked per day. Month view: month grid
// with dots/counts. Swipe left/right moves day / week / month.
// Focused date + view persist in Store::saveJson("calendar_state", ...).
//
// Full-refresh discipline: Ui::refresh(true) on view changes (including
// entering/leaving the detail view) and every 4th redraw; partial
// refresh otherwise (FULL_REFRESH_EVERY_N_TURNS from config.h).
//

#include "calendar.h"

namespace eink {

// ------------------------------------------------------------------ layout
// Content area: x 12..528 (516 px wide). Status bar occupies y 0..36,
// nav bar y 916..960.
static const int16_t kMargin   = 12;
static const int16_t kRight    = Ui::W - kMargin;          // 528
static const int16_t kWidth    = kRight - kMargin;         // 516
static const int16_t kSwitcherY = Ui::CONTENT_Y + 4;       // 40
static const int16_t kSwitcherH = 30;
static const int16_t kNavRowY   = 74;                      // week strip / nav row
static const int16_t kNavRowH   = 48;
static const int16_t kTimeLabelW = 48;
static const int16_t kEventX    = kMargin + kTimeLabelW + 4;  // 64
static const int16_t kEventW    = kRight - kEventX;           // 464
static const int16_t kBottom    = Ui::H - Ui::NAV_BAR_H;      // 916
static const int16_t kSwipeMin  = 40;  // min horizontal px for a swipe

static const char *const kWeekdayShort[7] = {"Sun", "Mon", "Tue", "Wed",
                                             "Thu", "Fri", "Sat"};
static const char *const kMonthName[12] = {"January", "February", "March",
    "April", "May", "June", "July", "August", "September", "October",
    "November", "December"};
static const char *const kMonthShort[12] = {"Jan", "Feb", "Mar", "Apr", "May",
    "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

// ------------------------------------------------------------------ state
static String s_todayKey;    // "YYYY-MM-DD", set by calendarInit
static String s_focusedKey;  // "YYYY-MM-DD", the date the views centre on
static uint8_t s_view = CALENDAR_VIEW_DAY;
static bool s_inDetail = false;
static CalendarEvent s_selected;  // copy of the event open in detail view
static uint32_t s_drawCount = 0;
static int s_lastView = -1;
static bool s_lastDetail = false;

// ------------------------------------------------------------------ hit test
// Every tappable rect drawn is recorded here (rebuilt on each draw);
// taps are tested against it, last drawn (topmost) first.
enum HitKind : uint8_t {
  kHitViewButton = 0,
  kHitArrow      = 1,  // value: -step / +step
  kHitDay        = 2,  // value: unused; date key in `key`
  kHitEvent      = 3,  // value: index into the events vector
  kHitBack       = 4,
};

struct HitRect {
  int16_t x, y, w, h;
  HitKind kind;
  int value;      // step for arrows, event index for events
  String key;     // date key for day hits
};

static std::vector<HitRect> s_hits;

static void addHit(int16_t x, int16_t y, int16_t w, int16_t h, HitKind kind,
                   int value = 0, const String &key = String("")) {
  HitRect r;
  r.x = x; r.y = y; r.w = w; r.h = h; r.kind = kind; r.value = value; r.key = key;
  s_hits.push_back(r);
}

static bool inRect(int16_t x, int16_t y, const HitRect &r) {
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

// ------------------------------------------------------------------ helpers
static bool parseKey(const String &key, DateParts &out) {
  return key.length() == 10 && parseIso(key, out);
}

static String formatKey(int y, int m, int d) {
  char buf[11];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
  return String(buf);
}

static String addMonths(const String &key, int n) {
  DateParts p;
  if (!parseKey(key, p)) return key;
  int m = p.month + n, y = p.year;
  while (m > 12) { m -= 12; y++; }
  while (m < 1) { m += 12; y--; }
  int d = p.day;
  int dim = daysInMonth(y, m);
  if (d > dim) d = dim;
  return formatKey(y, m, d);
}

static String weekStartKey(const String &key) {
  DateParts p;
  if (!parseKey(key, p)) return key;
  return addDays(key, -weekday(p.year, p.month, p.day));
}

// Minutes since midnight for a status-bar time string. Accepts ISO
// ("2026-12-08T17:34:00-07:00"), "17:34" and "5:34 PM". -1 if unknown.
static int timeStrToMinutes(const String &timeStr) {
  DateParts p;
  if (parseIso(timeStr, p) && timeStr.length() > 10) {
    return p.hour * 60 + p.minute;
  }
  int colon = timeStr.indexOf(':');
  if (colon < 1 || colon > 2) return -1;
  int hour = timeStr.substring(0, colon).toInt();
  int minute = timeStr.substring(colon + 1, colon + 3).toInt();
  if (minute < 0 || minute > 59) return -1;
  String rest = timeStr.substring(colon + 3);
  rest.toUpperCase();
  if (rest.indexOf("PM") >= 0) {
    if (hour < 12) hour += 12;
  } else if (rest.indexOf("AM") >= 0) {
    if (hour == 12) hour = 0;
  }
  if (hour < 0 || hour > 23) return -1;
  return hour * 60 + minute;
}

static String typeLabel(const String &type) {
  if (type == "class") return String("Class");
  if (type == "work") return String("Work");
  return String("Other");
}

// Shorten s to fit width w at text size, adding "..." when truncated.
static String truncateToWidth(const String &s, int16_t w, uint8_t size) {
  int16_t cw = Ui::charWidth(size);
  if (cw <= 0) return s;
  int maxChars = w / cw;
  if (maxChars < 1) maxChars = 1;
  if (s.length() <= maxChars) return s;
  if (maxChars <= 3) return s.substring(0, maxChars);
  return s.substring(0, maxChars - 3) + "...";
}

// Indices of events starting on the given date key, in vector order.
static std::vector<int> eventsOnDay(const std::vector<CalendarEvent> &events,
                                    const String &key) {
  std::vector<int> out;
  for (size_t i = 0; i < events.size(); i++) {
    if (dateKey(events[i].startIso) == key) out.push_back((int)i);
  }
  return out;
}

// All-day: starts at midnight and runs to midnight / end of day.
static bool isAllDay(const CalendarEvent &ev) {
  int startMin = minutesOfDay(ev.startIso);
  int endMin = minutesOfDay(ev.endIso);
  if (startMin != 0) return false;
  if (endMin == 0 || endMin >= 23 * 60 + 59) return true;
  // Midnight-to-midnight spanning into the next day also counts.
  return dateKey(ev.startIso) != dateKey(ev.endIso);
}

// "12:45 PM - 1:45 PM" range for an event.
static String eventTimeRange(const CalendarEvent &ev) {
  DateParts s, e;
  if (!parseIso(ev.startIso, s) || !parseIso(ev.endIso, e)) return String("");
  return time12h(s.hour, s.minute) + " - " + time12h(e.hour, e.minute);
}

static void persistState() {
  String json = "{\"view\":" + String(s_view) + ",\"focused\":\"" +
                s_focusedKey + "\"}";
  Store::saveJson("calendar_state", json);
}

static void setFocused(const String &key) {
  DateParts p;
  if (!parseKey(key, p)) return;
  s_focusedKey = key;
  persistState();
}

static void setView(uint8_t view) {
  if (view > CALENDAR_VIEW_MONTH) return;
  s_view = view;
  s_inDetail = false;
  persistState();
}

// ------------------------------------------------------------------ drawing
// View switcher row + the focused-date label on its right.
// Returns nothing; registers the three view-button hit rects.
static void drawSwitcher(const String &dateLabel) {
  static const char *const kLabels[3] = {"Day", "Week", "Month"};
  const int16_t bw = 112;
  for (uint8_t i = 0; i < 3; i++) {
    int16_t x = kMargin + i * (bw + 8);
    Ui::button(x, kSwitcherY, bw, kSwitcherH, String(kLabels[i]),
               s_view == i);
    addHit(x, kSwitcherY, bw, kSwitcherH, kHitViewButton, i);
  }
  Ui::textCentered(kMargin + 3 * (bw + 8), kSwitcherY + 8,
                   kRight - (kMargin + 3 * (bw + 8)), dateLabel, 2, true);
}

// "< label >" navigation row (Week and Month views). Arrow step is
// +/-1 month in Month view, +/-7 days (one week) in Week view.
static void drawNavRow(const String &label) {
  int step = (s_view == CALENDAR_VIEW_WEEK) ? 7 : 1;
  Ui::button(kMargin, kNavRowY, 40, 30, String("<"));
  addHit(kMargin, kNavRowY, 40, 30, kHitArrow, -step);
  Ui::button(kRight - 40, kNavRowY, 40, 30, String(">"));
  addHit(kRight - 40, kNavRowY, 40, 30, kHitArrow, step);
  Ui::textCentered(kMargin + 48, kNavRowY + 6, kWidth - 96, label, 2, true);
}

// One event block. Classes solid black, work hatched (outline +
// diagonal lines), other events outlined. Title (and time, when the
// block is tall enough) inside. Registers an event hit rect.
static void drawEventBlock(int16_t x, int16_t y, int16_t w, int16_t h,
                           const CalendarEvent &ev, int index) {
  if (h < 8) h = 8;
  if (ev.type == "class") {
    Ui::rect(x, y, w, h, true);
  } else {
    Ui::rect(x, y, w, h, false);
    if (ev.type == "work") {
      // Diagonal hatch: lines from the bottom-left edge to the top-right.
      for (int16_t hx = x + 10; hx < x + w + h; hx += 12) {
        int16_t x1 = hx - h + 2;
        int16_t y1 = y + h - 2;
        int16_t x2 = hx;
        int16_t y2 = y + 2;
        if (x1 < x) { y1 -= (x - x1); x1 = x; }
        if (x2 > x + w) { y2 += (x2 - (x + w)); x2 = x + w; }
        if (x1 < x2) Ui::line(x1, y1, x2, y2);
      }
    }
  }
  if (ev.type == "class") {
    // Solid-black block: white text.
    if (h >= 20) {
      Ui::textWhite(x + 4, y + 4, truncateToWidth(ev.title, w - 8, 2), 2, true);
    } else {
      Ui::textWhite(x + 4, y + 2, truncateToWidth(ev.title, w - 8, 1), 1, true);
    }
  } else if (h >= 20) {
    Ui::text(x + 4, y + 4, truncateToWidth(ev.title, w - 8, 2), 2, true);
  } else {
    Ui::text(x + 4, y + 2, truncateToWidth(ev.title, w - 8, 1), 1, true);
  }
  if (h >= 44) {
    String sub = eventTimeRange(ev);
    if (ev.room.length() > 0) sub += "  " + ev.room;
    Ui::text(x + 4, y + 26, truncateToWidth(sub, w - 8, 1), 1);
  }
  addHit(x, y, w, h, kHitEvent, index);
}

// Day label for the switcher: "Tue, Dec 8".
static String dayLabel(const String &key) {
  DateParts p;
  if (!parseKey(key, p)) return key;
  return String(kWeekdayShort[weekday(p.year, p.month, p.day)]) + ", " +
         String(kMonthShort[p.month - 1]) + " " + String(p.day);
}

// ---------------- Day view ----------------
static void drawDay(const std::vector<CalendarEvent> &events,
                    const String &timeStr) {
  std::vector<int> dayEvents = eventsOnDay(events, s_focusedKey);
  std::vector<int> allDay, timed;
  for (size_t i = 0; i < dayEvents.size(); i++) {
    if (isAllDay(events[dayEvents[i]])) allDay.push_back(dayEvents[i]);
    else timed.push_back(dayEvents[i]);
  }
  bool hasAllDay = !allDay.empty();

  drawSwitcher(dayLabel(s_focusedKey));

  // Week strip: 7 day cells for the focused week, with "<" / ">" arrows
  // at the ends that move by a week. Today gets a circled number;
  // the focused day gets an outlined cell. When all-day events are
  // present the strip compacts to numbers only so the all-day strip
  // still fits above the (fixed-top) timeline.
  DateParts fp;
  parseKey(s_focusedKey, fp);
  String weekStart = weekStartKey(s_focusedKey);
  int16_t stripH = hasAllDay ? 24 : kNavRowH;
  Ui::button(kMargin, kNavRowY + stripH / 2 - 15, 24, 30, String("<"));
  addHit(kMargin, kNavRowY + stripH / 2 - 15, 24, 30, kHitArrow, -7);
  Ui::button(kRight - 24, kNavRowY + stripH / 2 - 15, 24, 30, String(">"));
  addHit(kRight - 24, kNavRowY + stripH / 2 - 15, 24, 30, kHitArrow, 7);
  const int16_t cellW = 65;
  const int16_t cellX0 = 40;
  for (int i = 0; i < 7; i++) {
    String key = addDays(weekStart, i);
    DateParts p;
    parseKey(key, p);
    int16_t x = cellX0 + i * cellW;
    bool isToday = (key == s_todayKey);
    bool isFocused = (key == s_focusedKey);
    if (isFocused) Ui::rect(x, kNavRowY, cellW - 2, stripH, false);
    if (hasAllDay) {
      int16_t cx = x + (cellW - 2) / 2;
      if (isToday) Ui::circle(cx, kNavRowY + stripH / 2, 13, false);
      Ui::textCentered(x, kNavRowY + 4, cellW - 2, String(p.day), 2,
                       isToday || isFocused);
    } else {
      Ui::textCentered(x, kNavRowY + 4, cellW - 2,
                       String(kWeekdayShort[weekday(p.year, p.month, p.day)]),
                       1);
      int16_t cx = x + (cellW - 2) / 2;
      if (isToday) Ui::circle(cx, kNavRowY + 32, 13, false);
      Ui::textCentered(x, kNavRowY + 22, cellW - 2, String(p.day), 2,
                       isToday || isFocused);
    }
    addHit(x, kNavRowY, cellW - 2, stripH, kHitDay, 0, key);
  }

  // All-day strip (only when present): label + one block per event.
  if (hasAllDay) {
    int16_t ay = kNavRowY + stripH + 4;
    Ui::text(kMargin, ay + 4, String("All-day"), 1);
    int16_t bw = (int16_t)((kEventW) / (int)allDay.size());
    for (size_t i = 0; i < allDay.size(); i++) {
      int16_t bx = kEventX + (int16_t)i * bw;
      int16_t bwid = (i + 1 == allDay.size()) ? (kRight - bx) : bw - 4;
      drawEventBlock(bx, ay, bwid, 20, events[allDay[i]], allDay[i]);
    }
  }

  // Hourly timeline, 7 AM-10 PM.
  for (int h = CALENDAR_START_HOUR; h <= CALENDAR_END_HOUR; h++) {
    int16_t y = CALENDAR_TIMELINE_TOP + (h - CALENDAR_START_HOUR) * CALENDAR_HOUR_H;
    Ui::hline(kEventX, y, kEventW);
    int hour12 = h % 12;
    if (hour12 == 0) hour12 = 12;
    String label = String(hour12) + (h < 12 ? " AM" : " PM");
    Ui::text(kMargin, y + 16, label, 1);
  }

  // Event blocks, sized by real start/end times, clamped to 7 AM-10 PM.
  for (size_t i = 0; i < timed.size(); i++) {
    const CalendarEvent &ev = events[timed[i]];
    int startMin = minutesOfDay(ev.startIso);
    int endMin = minutesOfDay(ev.endIso);
    if (startMin < 0 || endMin < 0 || endMin <= startMin) continue;
    if (endMin <= CALENDAR_TIMELINE_MIN || startMin >= CALENDAR_TIMELINE_MAX) {
      continue;  // entirely outside the visible timeline
    }
    if (startMin < CALENDAR_TIMELINE_MIN) startMin = CALENDAR_TIMELINE_MIN;
    if (endMin > CALENDAR_TIMELINE_MAX) endMin = CALENDAR_TIMELINE_MAX;
    int16_t y = CALENDAR_TIMELINE_TOP +
                (int16_t)((startMin - CALENDAR_TIMELINE_MIN) * CALENDAR_HOUR_H / 60);
    int16_t h = (int16_t)((endMin - startMin) * CALENDAR_HOUR_H / 60);
    if (h < 18) h = 18;
    drawEventBlock(kEventX, y, kEventW, h, ev, timed[i]);
  }

  // NOW line, only on today.
  if (s_focusedKey == s_todayKey) {
    int nowMin = timeStrToMinutes(timeStr);
    if (nowMin >= CALENDAR_TIMELINE_MIN && nowMin <= CALENDAR_TIMELINE_MAX) {
      int16_t y = CALENDAR_TIMELINE_TOP +
                  (int16_t)((nowMin - CALENDAR_TIMELINE_MIN) * CALENDAR_HOUR_H / 60);
      Ui::text(kMargin, y - 6, String("NOW"), 1, true);
      Ui::hline(kEventX, y - 1, kEventW);
      Ui::hline(kEventX, y, kEventW);
      Ui::hline(kEventX, y + 1, kEventW);
      Ui::circle(kEventX, y, 4, true);
    }
  }

  if (dayEvents.empty()) {
    Ui::textCentered(kEventX, CALENDAR_TIMELINE_TOP + 100, kEventW,
                     String("No events today"), 2);
  }
}

// ---------------- Week view ----------------
static void drawWeek(const std::vector<CalendarEvent> &events) {
  String start = weekStartKey(s_focusedKey);
  DateParts sp;
  parseKey(start, sp);
  String end = addDays(start, 6);
  DateParts ep;
  parseKey(end, ep);
  String label = String("Week of ") + String(kMonthShort[sp.month - 1]) +
                 " " + String(sp.day);
  drawSwitcher(label);
  drawNavRow(label);

  const int16_t colW = 73;
  const int16_t headY = 112;
  const int16_t headH = 34;
  const int16_t areaY = headY + headH + 4;  // 150
  // Column headers (tap a day to open it) + whole-column day hits.
  for (int i = 0; i < 7; i++) {
    String key = addDays(start, i);
    DateParts p;
    parseKey(key, p);
    int16_t x = kMargin + i * colW;
    bool isToday = (key == s_todayKey);
    bool isFocused = (key == s_focusedKey);
    if (isFocused) Ui::rect(x, headY, colW - 1, headH, false);
    Ui::textCentered(x, headY + 2, colW - 1,
                     String(kWeekdayShort[weekday(p.year, p.month, p.day)]), 1,
                     isToday || isFocused);
    Ui::textCentered(x, headY + 16, colW - 1, String(p.day), 2,
                     isToday || isFocused);
    if (isToday) Ui::circle(x + (colW - 1) / 2, headY + 24, 12, false);
    addHit(x, headY, colW - 1, kBottom - headY, kHitDay, 0, key);
  }

  // Event blocks stacked in each column (fixed height, "+N more" on overflow).
  const int16_t blockH = 48;
  const int16_t gap = 4;
  for (int i = 0; i < 7; i++) {
    String key = addDays(start, i);
    std::vector<int> dayEvents = eventsOnDay(events, key);
    int16_t x = kMargin + i * colW;
    int16_t y = areaY;
    size_t shown = 0;
    for (size_t j = 0; j < dayEvents.size(); j++) {
      if (y + blockH > kBottom) break;
      drawEventBlock(x + 1, y, colW - 3, blockH, events[dayEvents[j]],
                     dayEvents[j]);
      y += blockH + gap;
      shown++;
    }
    if (shown < dayEvents.size()) {
      Ui::text(x + 2, y, "+" + String(dayEvents.size() - shown) + " more", 1);
    }
  }
}

// ---------------- Month view ----------------
static void drawMonth(const std::vector<CalendarEvent> &events) {
  DateParts fp;
  parseKey(s_focusedKey, fp);
  String label = String(kMonthName[fp.month - 1]) + " " + String(fp.year);
  drawSwitcher(label);
  drawNavRow(label);

  const int16_t colW = 73;
  const int16_t headY = 108;
  Ui::hline(kMargin, headY + 22, kWidth);
  for (int i = 0; i < 7; i++) {
    Ui::textCentered(kMargin + i * colW, headY, colW - 1,
                     String(kWeekdayShort[i]), 1);
  }

  int firstWd = weekday(fp.year, fp.month, 1);
  int dim = daysInMonth(fp.year, fp.month);
  int rows = (firstWd + dim + 6) / 7;
  if (rows < 1) rows = 1;
  const int16_t gridY = headY + 26;  // 134
  int16_t cellH = (int16_t)((kBottom - gridY) / rows);
  for (int r = 0; r < rows; r++) {
    for (int c = 0; c < 7; c++) {
      int day = r * 7 + c - firstWd + 1;
      int16_t x = kMargin + c * colW;
      int16_t y = gridY + r * cellH;
      Ui::rect(x, y, colW - 1, cellH - 1, false);
      if (day < 1 || day > dim) continue;
      String key = formatKey(fp.year, fp.month, day);
      bool isToday = (key == s_todayKey);
      bool isFocused = (key == s_focusedKey);
      if (isFocused) Ui::rect(x + 2, y + 2, colW - 5, cellH - 5, false);
      if (isToday) Ui::circle(x + 16, y + 14, 12, false);
      Ui::text(x + 6, y + 6, String(day), 2, isToday || isFocused);
      // Dots (up to 3) + count for days with events.
      std::vector<int> dayEvents = eventsOnDay(events, key);
      if (!dayEvents.empty()) {
        int16_t dy = y + cellH - 12;
        int dots = dayEvents.size() < 3 ? (int)dayEvents.size() : 3;
        for (int d = 0; d < dots; d++) {
          Ui::circle(x + 12 + d * 12, dy, 3, true);
        }
        if (dayEvents.size() > 3) {
          Ui::text(x + 12 + dots * 12 + 2, dy - 6,
                   "+" + String(dayEvents.size() - 3), 1);
        } else {
          Ui::text(x + 12 + dots * 12 + 4, dy - 6,
                   String(dayEvents.size()), 1);
        }
      }
      addHit(x, y, colW - 1, cellH - 1, kHitDay, 0, key);
    }
  }
}

// ---------------- Detail / recap view ----------------
static void drawDetail() {
  Ui::button(kMargin, kSwitcherY, 96, kSwitcherH, String("< Back"));
  addHit(kMargin, kSwitcherY, 96, kSwitcherH, kHitBack);

  int16_t y = kSwitcherY + kSwitcherH + 12;  // 82
  int lines = Ui::textWrapped(kMargin, y, kWidth, s_selected.title, 3, 0);
  y += (int16_t)(lines * (8 * 3 + 4)) + 8;
  Ui::text(kMargin, y, eventTimeRange(s_selected), 2, true);
  y += 30;
  if (s_selected.room.length() > 0) {
    Ui::text(kMargin, y, "Room: " + s_selected.room, 2);
    y += 30;
  }
  Ui::text(kMargin, y, "Type: " + typeLabel(s_selected.type), 2);
  y += 30;
  Ui::hline(kMargin, y, kWidth);
  y += 16;
  if (s_selected.type == "class") {
    Ui::text(kMargin, y, String("Before-class recap"), 2, true);
  } else if (s_selected.recap.length() > 0) {
    Ui::text(kMargin, y, String("Notes"), 2, true);
  }
  y += 30;
  if (s_selected.recap.length() > 0) {
    Ui::textWrapped(kMargin, y, kWidth, s_selected.recap, 2, 0);
  } else {
    Ui::textWrapped(kMargin, y, kWidth,
                    String("No recap yet — notes sync with the morning update."),
                    2, 0);
  }
  Ui::footerHint(String("Tap Back to return to the calendar."));
}

// ------------------------------------------------------------------ public API
void calendarInit(const String &todayKey) {
  s_todayKey = todayKey;
  s_inDetail = false;
  s_drawCount = 0;
  s_lastView = -1;
  s_lastDetail = false;

  // Persisted state wins when it parses and looks valid.
  bool restored = false;
  String saved = Store::loadJson("calendar_state", "");
  if (saved.length() > 0) {
    int vi = saved.indexOf("\"view\":");
    int fi = saved.indexOf("\"focused\":\"");
    if (vi >= 0 && fi >= 0) {
      int view = saved.substring(vi + 7).toInt();
      String focused = saved.substring(fi + 11, fi + 11 + 10);
      DateParts p;
      if (view >= 0 && view <= 2 && parseKey(focused, p)) {
        s_view = (uint8_t)view;
        s_focusedKey = focused;
        restored = true;
      }
    }
  }
  if (!restored) {
    DateParts p;
    s_focusedKey = parseKey(todayKey, p) ? todayKey : String("");
    Settings settings = Store::loadSettings();
    s_view = settings.calendarDefaultView <= CALENDAR_VIEW_MONTH
                 ? settings.calendarDefaultView
                 : CALENDAR_VIEW_DAY;
    persistState();
  }
}

void calendarDraw(const std::vector<CalendarEvent> &events,
                  const String &timeStr, uint8_t batteryPct,
                  bool wifiConnected) {
  s_hits.clear();
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);

  if (s_focusedKey.length() < 10) {
    Ui::text(kMargin, Ui::CONTENT_Y + 20,
             String("Calendar not initialised — call calendarInit."), 2);
    Ui::refresh(true);
    return;
  }

  if (s_inDetail) {
    drawDetail();
  } else if (s_view == CALENDAR_VIEW_WEEK) {
    drawWeek(events);
  } else if (s_view == CALENDAR_VIEW_MONTH) {
    drawMonth(events);
  } else {
    drawDay(events, timeStr);
  }

  // Full refresh on view changes (incl. entering/leaving detail) and
  // every FULL_REFRESH_EVERY_N_TURNS-th redraw; partial otherwise.
  s_drawCount++;
  bool viewChanged = ((int)s_view != s_lastView) || (s_inDetail != s_lastDetail);
  bool full = viewChanged ||
              (s_drawCount % FULL_REFRESH_EVERY_N_TURNS == 0);
  s_lastView = (int)s_view;
  s_lastDetail = s_inDetail;
  Ui::refresh(full);
}

bool calendarTap(int16_t x, int16_t y,
                 const std::vector<CalendarEvent> &events) {
  if (s_inDetail) {
    // Detail view is full-screen: any content tap is ours; only Back
    // (registered in s_hits) does anything.
    for (int i = (int)s_hits.size() - 1; i >= 0; i--) {
      if (s_hits[i].kind == kHitBack && inRect(x, y, s_hits[i])) {
        s_inDetail = false;
        return true;
      }
    }
    if (y >= Ui::CONTENT_Y && y < kBottom) return true;
    return false;
  }

  for (int i = (int)s_hits.size() - 1; i >= 0; i--) {
    const HitRect &r = s_hits[i];
    if (!inRect(x, y, r)) continue;
    switch (r.kind) {
      case kHitViewButton:
        setView((uint8_t)r.value);
        return true;
      case kHitArrow: {
        if (s_view == CALENDAR_VIEW_MONTH) {
          setFocused(addMonths(s_focusedKey, r.value));
        } else {
          // Day view arrows move by a week; Week view by a week too.
          setFocused(addDays(s_focusedKey, r.value));
        }
        return true;
      }
      case kHitDay:
        setFocused(r.key);
        if (s_view != CALENDAR_VIEW_DAY) setView(CALENDAR_VIEW_DAY);
        return true;
      case kHitEvent:
        if (r.value >= 0 && r.value < (int)events.size()) {
          s_selected = events[r.value];
          s_inDetail = true;
          return true;
        }
        return false;
      case kHitBack:
        return false;  // no Back button outside the detail view
    }
  }
  return false;
}

bool calendarSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
  if (s_inDetail) return false;
  int16_t signedDx = x2 - x1;
  int16_t signedDy = y2 - y1;
  int16_t adx = signedDx < 0 ? -signedDx : signedDx;
  int16_t ady = signedDy < 0 ? -signedDy : signedDy;
  if (adx < kSwipeMin) return false;
  if (ady > adx) return false;  // mostly vertical: not our swipe
  int step = (signedDx < 0) ? 1 : -1;  // swipe left = forward in time
  if (s_view == CALENDAR_VIEW_MONTH) {
    setFocused(addMonths(s_focusedKey, step));
  } else if (s_view == CALENDAR_VIEW_WEEK) {
    setFocused(addDays(s_focusedKey, step * 7));
  } else {
    setFocused(addDays(s_focusedKey, step));
  }
  return true;
}

void calendarSetView(uint8_t view) { setView(view); }

uint8_t calendarView() { return s_view; }

String calendarFocusedDate() { return s_focusedKey; }

}  // namespace eink
