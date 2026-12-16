#pragma once
//
// timeutil.h — ISO 8601 parsing and date math for Calendar / Homework.
// No RTC dependency: callers pass the current date/time (from the
// PCF8563 RTC, synced by WiFi) as ISO strings.
//

#include <Arduino.h>

namespace eink {

struct DateParts {
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
  bool valid = false;
};

// Parse "2026-12-08T12:45:00-07:00" (timezone suffix ignored — the
// hosted data is already in Isaiah's local time, America/Boise).
bool parseIso(const String &iso, DateParts &out);

// Minutes since midnight for an ISO datetime, -1 if unparsable.
int minutesOfDay(const String &iso);
// "YYYY-MM-DD" key for an ISO datetime.
String dateKey(const String &iso);
// Weekday for a date: 0 = Sunday … 6 = Saturday.
int weekday(int y, int m, int d);
int daysInMonth(int y, int m);
// "Dec 8" style short date.
String shortDate(const DateParts &p);
// "12:45 PM" style 12-hour time.
String time12h(int hour24, int minute);
// "32 min left" / "1h 5m left" for a duration in minutes.
String timeLeftString(int minutes);
// Add n days to a YYYY-MM-DD key, returning the new key.
String addDays(const String &dateKeyStr, int n);
// Compare two YYYY-MM-DD keys: -1 / 0 / 1.
int compareDateKeys(const String &a, const String &b);
// Whole days from a to b (b - a); negative if b is before a,
// 0 if either key is unparsable. Used by FSRS elapsed-time math.
int daysBetweenKeys(const String &a, const String &b);

}  // namespace eink
