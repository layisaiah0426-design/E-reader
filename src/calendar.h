#pragma once
//
// calendar.h — Google Calendar style calendar app for the e-ink device.
//
// Day / Week / Month views, clickable events, and a before-class recap
// detail view. All drawing goes through Ui:: (Serial-logging stubs for
// now); this module never touches display.* / GxEPD2 directly.
//

#include <Arduino.h>
#include <vector>

#include "config.h"
#include "data.h"
#include "store.h"
#include "timeutil.h"
#include "types.h"
#include "ui.h"

namespace eink {

// View ids (stored in Settings.calendarDefaultView and calendar_state).
static const uint8_t CALENDAR_VIEW_DAY   = 0;
static const uint8_t CALENDAR_VIEW_WEEK  = 1;
static const uint8_t CALENDAR_VIEW_MONTH = 2;

// Timeline layout (Day view). The hour height is fixed by the spec:
// one hour = (CONTENT_H - 90) / 15 px, i.e. (880 - 90) / 15 = 52 px,
// so the 7:00-22:00 timeline (15 h x 52 px = 780 px) starts at
// CONTENT_Y + 90 and ends 10 px above the nav bar.
static const int16_t CALENDAR_START_HOUR = 7;   // 7 AM
static const int16_t CALENDAR_END_HOUR   = 22;  // 10 PM
static const int16_t CALENDAR_HOURS      = CALENDAR_END_HOUR - CALENDAR_START_HOUR;  // 15
static const int16_t CALENDAR_HOUR_H     = (Ui::CONTENT_H - 90) / CALENDAR_HOURS;    // 52 px
static const int16_t CALENDAR_TIMELINE_TOP = Ui::CONTENT_Y + 90;  // y = 126
static const int16_t CALENDAR_TIMELINE_MIN = CALENDAR_START_HOUR * 60;  // 420
static const int16_t CALENDAR_TIMELINE_MAX = CALENDAR_END_HOUR * 60;    // 1320

// todayKey "YYYY-MM-DD": sets the focused date and the default view
// (persisted calendar_state wins; otherwise Settings.calendarDefaultView).
void calendarInit(const String &todayKey);

// Draw the current view (or the event detail view) for the given events.
void calendarDraw(const std::vector<CalendarEvent> &events, const String &timeStr,
                  uint8_t batteryPct, bool wifiConnected);

// Returns true if the tap was handled by the calendar.
bool calendarTap(int16_t x, int16_t y, const std::vector<CalendarEvent> &events);

// Swipe left/right changes day (Day view), week (Week view) or month
// (Month view). Returns true if handled.
bool calendarSwipe(int16_t x1, int16_t y1, int16_t x2, int16_t y2);

void calendarSetView(uint8_t view);
uint8_t calendarView();
String calendarFocusedDate();

}  // namespace eink
