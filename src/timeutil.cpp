//
// timeutil.cpp — ISO 8601 parsing and date math.
//

#include "timeutil.h"

namespace eink {

bool parseIso(const String &iso, DateParts &out) {
  // "2026-12-08T12:45:00-07:00" — need at least YYYY-MM-DD.
  if (iso.length() < 10) return false;
  out.year = iso.substring(0, 4).toInt();
  out.month = iso.substring(5, 7).toInt();
  out.day = iso.substring(8, 10).toInt();
  out.hour = 0; out.minute = 0; out.second = 0;
  if (iso.length() >= 16 && iso[10] == 'T') {
    out.hour = iso.substring(11, 13).toInt();
    out.minute = iso.substring(14, 16).toInt();
    if (iso.length() >= 19) out.second = iso.substring(17, 19).toInt();
  }
  out.valid = (out.year > 2000 && out.month >= 1 && out.month <= 12 &&
               out.day >= 1 && out.day <= 31);
  return out.valid;
}

int minutesOfDay(const String &iso) {
  DateParts p;
  if (!parseIso(iso, p)) return -1;
  return p.hour * 60 + p.minute;
}

String dateKey(const String &iso) {
  if (iso.length() < 10) return String("");
  return iso.substring(0, 10);
}

int weekday(int y, int m, int d) {
  // Zeller's congruence: 0 = Sunday … 6 = Saturday.
  if (m < 3) { m += 12; y -= 1; }
  int K = y % 100, J = y / 100;
  int h = (d + (13 * (m + 1)) / 5 + K + K / 4 + J / 4 + 5 * J) % 7;
  return (h + 6) % 7;  // Zeller: 0 = Saturday
}

int daysInMonth(int y, int m) {
  static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2) {
    bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
    return leap ? 29 : 28;
  }
  if (m < 1 || m > 12) return 30;
  return dm[m - 1];
}

String shortDate(const DateParts &p) {
  static const char *mon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (!p.valid) return String("?");
  return String(mon[p.month - 1]) + " " + String(p.day);
}

String time12h(int hour24, int minute) {
  int h = hour24 % 12;
  if (h == 0) h = 12;
  String m = minute < 10 ? "0" + String(minute) : String(minute);
  return String(h) + ":" + m + (hour24 < 12 ? " AM" : " PM");
}

String timeLeftString(int minutes) {
  if (minutes < 1) return String("<1 min left");
  if (minutes < 60) return String(minutes) + " min left";
  return String(minutes / 60) + "h " + String(minutes % 60) + "m left";
}

String addDays(const String &key, int n) {
  DateParts p;
  if (!parseIso(key, p)) return key;
  int d = p.day + n, m = p.month, y = p.year;
  while (d > daysInMonth(y, m)) { d -= daysInMonth(y, m); m++; if (m > 12) { m = 1; y++; } }
  while (d < 1) { m--; if (m < 1) { m = 12; y--; } d += daysInMonth(y, m); }
  char buf[11];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
  return String(buf);
}

int compareDateKeys(const String &a, const String &b) {
  if (a == b) return 0;
  return a < b ? -1 : 1;
}

namespace {
// Days since civil 1970-01-01 (Howard Hinnant's algorithm).
long daysFromCivil(int y, int m, int d) {
  y -= m <= 2 ? 1 : 0;
  long era = (y >= 0 ? y : y - 399) / 400;
  long yoe = y - era * 400;
  long mp = (m + 9) % 12;
  long doy = (153 * mp + 2) / 5 + d - 1;
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}
}  // namespace

int daysBetweenKeys(const String &a, const String &b) {
  DateParts pa, pb;
  if (!parseIso(a, pa) || !parseIso(b, pb)) return 0;
  long diff = daysFromCivil(pb.year, pb.month, pb.day) -
              daysFromCivil(pa.year, pa.month, pa.day);
  return (int)diff;
}

}  // namespace eink
