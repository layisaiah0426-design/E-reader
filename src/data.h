#pragma once
//
// data.h — hosted-JSON structs + fetch/parse interface.
// The hosted page is the single source of truth. The device never
// talks to Canvas, Google Calendar, Spotify, or Ground News directly.
//

#include <Arduino.h>
#include <vector>

namespace eink {

// One class / work / other block on the calendar.
struct CalendarEvent {
  String title;
  String startIso;  // ISO 8601 with timezone, e.g. 2026-12-08T12:45:00-07:00
  String endIso;
  String room;
  String type;      // "class" | "work" | "other"
  String recap;     // before-class recap, from Notion/Granola notes
};

// One homework item, sorted by due date.
struct HomeworkItem {
  String title;
  String course;
  String dueIso;
};

// One news headline (Ground News Last 24).
struct NewsItem {
  String headline;
  String summary;   // 1-line summary
  bool phone = false;  // ★ PHONE — read further on phone
};

// One flashcard.
struct Flashcard {
  String deck;   // class / Notion deck name, e.g. "PHIL 110"
  String front;
  String back;
  String trick;  // memory trick
};

// One book available to download to the SD card.
struct BookInfo {
  String title;
  String file;   // filename on SD, e.g. "books/example.epub"
  String url;    // hosted URL to download from, if not on SD
};

struct DigestData {
  String date;
  std::vector<CalendarEvent> classes;
  std::vector<HomeworkItem> homework;
  std::vector<NewsItem> news;
};

// Everything fetched from the hosted page in one go.
struct HostedData {
  String generatedAt;
  DigestData digest;
  std::vector<CalendarEvent> calendar;
  std::vector<HomeworkItem> homework;
  std::vector<NewsItem> news;
  std::vector<Flashcard> flashcards;
  std::vector<BookInfo> books;
};

// Fetch HOSTED_BASE_URL + HOSTED_DATA_PATH over WiFi and parse it.
// Returns true on success. On failure the previous data stays in place.
bool fetchHostedData(HostedData &out);

// Fetch the raw hosted JSON body (used by the Weather and Spotify
// modules, which parse their own sections out of it).
bool fetchHostedJson(String &out);

// Fetch only the checked sections (Refresh checkbox picker).
// Sections: "digest", "calendar", "homework", "news", "flashcards", "reader"
bool fetchSelected(const std::vector<String> &sections, HostedData &out);

// Parse a JSON string into HostedData. Returns true on success.
bool parseHostedJson(const String &json, HostedData &out);

// Sort homework by due date (earliest first).
void sortHomeworkByDueDate(std::vector<HomeworkItem> &items);

}  // namespace eink
