//
// data.cpp — fetch + parse the hosted JSON page.
// See README.md for the JSON format.
//

#include "data.h"
#include "config.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <algorithm>

namespace eink {

namespace {

void parseCalendarEvent(const JsonObject &obj, CalendarEvent &ev) {
  ev.title   = obj["title"] | "";
  ev.startIso = obj["start"] | "";
  ev.endIso   = obj["end"] | "";
  ev.room    = obj["room"] | "";
  ev.type    = obj["type"] | "other";
  ev.recap   = obj["recap"] | "";
}

void parseHomeworkItem(const JsonObject &obj, HomeworkItem &item) {
  item.title  = obj["title"] | "";
  item.course = obj["course"] | "";
  item.dueIso = obj["due"] | "";
}

void parseNewsItem(const JsonObject &obj, NewsItem &item) {
  item.headline = obj["headline"] | "";
  item.summary  = obj["summary"] | "";
  item.phone    = obj["phone"] | false;
}

void parseFlashcard(const JsonObject &obj, Flashcard &card) {
  card.deck  = obj["deck"] | "";
  card.front = obj["front"] | "";
  card.back  = obj["back"] | "";
  card.trick = obj["trick"] | "";
}

void parseBook(const JsonObject &obj, BookInfo &book) {
  book.title = obj["title"] | "";
  book.file  = obj["file"] | "";
  book.url   = obj["url"] | "";
}

}  // namespace

void sortHomeworkByDueDate(std::vector<HomeworkItem> &items) {
  // ISO 8601 strings sort lexicographically in due order.
  std::sort(items.begin(), items.end(),
            [](const HomeworkItem &a, const HomeworkItem &b) {
              return a.dueIso < b.dueIso;
            });
}

bool parseHostedJson(const String &json, HostedData &out) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    Serial.print("JSON parse failed: ");
    Serial.println(err.c_str());
    return false;
  }

  HostedData parsed;
  parsed.generatedAt = doc["generated_at"] | "";

  // Digest: Classes, then Homework, then News (locked order).
  JsonObject digest = doc["digest"];
  if (!digest.isNull()) {
    parsed.digest.date = digest["date"] | "";
    for (JsonObject c : digest["classes"].as<JsonArray>()) {
      CalendarEvent ev;
      parseCalendarEvent(c, ev);
      parsed.digest.classes.push_back(ev);
    }
    for (JsonObject h : digest["homework"].as<JsonArray>()) {
      HomeworkItem item;
      parseHomeworkItem(h, item);
      parsed.digest.homework.push_back(item);
    }
    for (JsonObject n : digest["news"].as<JsonArray>()) {
      NewsItem item;
      parseNewsItem(n, item);
      parsed.digest.news.push_back(item);
    }
  }

  for (JsonObject e : doc["calendar"]["events"].as<JsonArray>()) {
    CalendarEvent ev;
    parseCalendarEvent(e, ev);
    parsed.calendar.push_back(ev);
  }
  for (JsonObject h : doc["homework"].as<JsonArray>()) {
    HomeworkItem item;
    parseHomeworkItem(h, item);
    parsed.homework.push_back(item);
  }
  sortHomeworkByDueDate(parsed.homework);

  for (JsonObject n : doc["news"].as<JsonArray>()) {
    NewsItem item;
    parseNewsItem(n, item);
    parsed.news.push_back(item);
  }
  for (JsonObject f : doc["flashcards"].as<JsonArray>()) {
    Flashcard card;
    parseFlashcard(f, card);
    parsed.flashcards.push_back(card);
  }
  for (JsonObject b : doc["books"].as<JsonArray>()) {
    BookInfo book;
    parseBook(b, book);
    parsed.books.push_back(book);
  }

  out = parsed;
  return true;
}

bool fetchHostedJson(String &out) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("fetchHostedJson: WiFi not connected");
    return false;
  }
  String url = String(HOSTED_BASE_URL) + HOSTED_DATA_PATH;
  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.begin(url);
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.print("fetchHostedJson: HTTP ");
    Serial.println(code);
    http.end();
    return false;
  }
  out = http.getString();
  http.end();
  return true;
}

bool fetchHostedData(HostedData &out) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("fetchHostedData: WiFi not connected");
    return false;
  }

  String url = String(HOSTED_BASE_URL) + HOSTED_DATA_PATH;
  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.begin(url);
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    Serial.print("fetchHostedData: HTTP ");
    Serial.println(code);
    http.end();
    return false;
  }

  String body = http.getString();
  http.end();
  return parseHostedJson(body, out);
}

bool fetchSelected(const std::vector<String> &sections, HostedData &out) {
  // Starter implementation: the hosted page is one JSON file, so a
  // selective fetch still downloads the whole file and keeps only the
  // checked sections. A future hosted API could split this per section.
  // Sections: "digest", "calendar", "homework", "news", "flashcards", "reader"
  HostedData fresh;
  if (!fetchHostedData(fresh)) return false;

  auto wanted = [&](const char *name) {
    return std::find(sections.begin(), sections.end(), String(name)) != sections.end();
  };

  if (wanted("digest"))    out.digest    = fresh.digest;
  if (wanted("calendar"))  out.calendar  = fresh.calendar;
  if (wanted("homework"))  out.homework  = fresh.homework;
  if (wanted("news"))      out.news      = fresh.news;
  if (wanted("flashcards")) out.flashcards = fresh.flashcards;
  if (wanted("reader"))    out.books     = fresh.books;
  out.generatedAt = fresh.generatedAt;
  return true;
}

}  // namespace eink
