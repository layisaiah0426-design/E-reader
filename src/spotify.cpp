
//
// spotify.cpp — Spotify remote: Now Playing + queue ONLY (no playlists).
//
// *** SERVER-SIDE RELAY TODO — NOT IN THIS REPO ***
//   Commands (play/pause/next/prev/volume/skip_to) are POSTed to
//   HOSTED_BASE_URL + "/spotify-cmd" (see postSpotifyCommand()), but
//   no server in this repo receives that POST or drives Spotify.
//   Until the relay endpoint is built, commands are sent and nothing
//   acts on them; postSpotifyCommand() returns false and taps show
//   "Command failed". The screen still works for DISPLAY whenever
//   the hosted JSON (assistant-updated) carries "spotify" data.
//
// The device never talks to Spotify directly and holds no Spotify
// credentials. All drawing goes through Ui:: (Serial-logging stubs
// for now — no display.* / GxEPD2 calls here).
//

#include "spotify.h"
#include "config.h"
#include "store.h"
#include "ui.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>

namespace eink {

namespace {

// ---------------------------------------------------------------- state
SpotifyState g_state;        // local Now Playing + queue state
bool g_stateLoaded = false;  // true once persisted state was loaded
uint8_t g_drawCount = 0;     // full refresh every 4th redraw

// Hit rects for the buttons drawn by the last spotifyDraw() call.
struct HitRect {
  int16_t x = 0, y = 0, w = 0, h = 0;
  bool contains(int16_t px, int16_t py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};

HitRect g_playPauseRect;  // big centre transport button
HitRect g_prevRect;
HitRect g_nextRect;
HitRect g_volDownRect;
HitRect g_volUpRect;
HitRect g_refreshRect;    // "Nothing playing" screen only

struct QueueHit {
  HitRect rect;
  int index = 0;  // index into g_state.queue
};
std::vector<QueueHit> g_queueHits;

// Layout (540x960 panel; header() ends at y = CONTENT_Y + 44 = 80).
const int16_t kMargin = 24;
const int16_t kContentW = Ui::W - 2 * kMargin;  // 492
const int16_t kQueueRowH = 52;
const int16_t kMaxQueueRows = 5;   // rows that fit above the nav bar
const int kVolumeStep = 5;         // volume -/+ step

// Serialize the local state as {"spotify":{...}} so it can be
// persisted with Store and re-parsed by parseSpotifyJson().
String serializeState(const SpotifyState &s) {
  JsonDocument doc;
  JsonObject sp = doc["spotify"].to<JsonObject>();
  sp["playing"] = s.playing;
  JsonObject track = sp["track"].to<JsonObject>();
  track["title"] = s.current.title;
  track["artist"] = s.current.artist;
  track["duration_sec"] = s.current.durationSec;
  sp["position_sec"] = s.positionSec;
  sp["volume"] = s.volume;
  JsonArray queue = sp["queue"].to<JsonArray>();
  for (const SpotifyTrack &t : s.queue) {
    JsonObject item = queue.add<JsonObject>();
    item["title"] = t.title;
    item["artist"] = t.artist;
    item["duration_sec"] = t.durationSec;
  }
  String out;
  serializeJson(doc, out);
  return out;
}

void persistState() {
  Store::saveJson("spotify", serializeState(g_state));
}

// Load the last persisted state once (first spotifyState() / draw).
void ensureLoaded() {
  if (g_stateLoaded) return;
  g_stateLoaded = true;
  String saved = Store::loadJson("spotify", "");
  if (saved.length() == 0) return;
  SpotifyState restored = parseSpotifyJson(saved);
  // A persisted "not playing" state is valid, not an error: keep it
  // but clear the parse-failure flavour of lastError.
  if (restored.lastError == "invalid JSON" ||
      restored.lastError == "no spotify data") {
    return;
  }
  g_state = restored;
}

int clampInt(int v, int lo, int hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

void clearHitRects() {
  g_playPauseRect = HitRect();
  g_prevRect = HitRect();
  g_nextRect = HitRect();
  g_volDownRect = HitRect();
  g_volUpRect = HitRect();
  g_refreshRect = HitRect();
  g_queueHits.clear();
}

}  // namespace

// ---------------------------------------------------------------- parsing

SpotifyState parseSpotifyJson(const String &json) {
  SpotifyState s;
  if (json.length() == 0) {
    s.playing = false;
    s.lastError = "no spotify data";
    return s;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    Serial.print("parseSpotifyJson: JSON parse failed: ");
    Serial.println(err.c_str());
    s.playing = false;
    s.lastError = "invalid JSON";
    return s;
  }

  JsonObject sp = doc["spotify"];
  if (sp.isNull()) {
    s.playing = false;
    s.lastError = "no spotify data";
    return s;
  }

  s.playing = sp["playing"] | false;

  JsonObject track = sp["track"];
  if (!track.isNull()) {
    s.current.title = track["title"] | "";
    s.current.artist = track["artist"] | "";
    s.current.durationSec = track["duration_sec"] | 0;
  }
  s.positionSec = sp["position_sec"] | 0;
  s.volume = clampInt(sp["volume"] | 50, 0, 100);
  if (s.current.durationSec > 0) {
    s.positionSec = clampInt(s.positionSec, 0, s.current.durationSec);
  } else if (s.positionSec < 0) {
    s.positionSec = 0;
  }

  JsonArray queue = sp["queue"];
  if (!queue.isNull()) {
    for (JsonObject item : queue) {
      SpotifyTrack t;
      t.title = item["title"] | "";
      t.artist = item["artist"] | "";
      t.durationSec = item["duration_sec"] | 0;
      s.queue.push_back(t);
    }
  }

  if (!s.playing) {
    // Valid data, just nothing playing on the phone right now.
    s.lastError = "phone not playing";
  }
  return s;
}

// ---------------------------------------------------------------- state

void spotifyUpdateFromHosted(const SpotifyState &s) {
  ensureLoaded();
  g_state = s;
  persistState();
  Serial.print("spotify: updated from hosted, playing=");
  Serial.println(s.playing ? "yes" : "no");
}

SpotifyState spotifyState() {
  ensureLoaded();
  return g_state;
}

void spotifyTick() {
  ensureLoaded();
  if (!g_state.playing) return;
  if (g_state.current.durationSec > 0 &&
      g_state.positionSec >= g_state.current.durationSec) {
    return;  // at the end of the track: wait for the next hosted update
  }
  g_state.positionSec++;
}

// ---------------------------------------------------------------- helpers

String formatSecs(int secs) {
  if (secs < 0) secs = 0;
  String out = String(secs / 60);
  out += ":";
  int rem = secs % 60;
  if (rem < 10) out += "0";
  out += String(rem);
  return out;
}

// ---------------------------------------------------------------- commands

bool postSpotifyCommand(const String &cmd, int value) {
  // NOTE: the server side of this relay does not exist yet (see the
  // header). Until it does, this POST goes nowhere useful and the
  // call returns false. The display side is unaffected.
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("postSpotifyCommand: WiFi not connected");
    return false;
  }

  JsonDocument doc;
  doc["cmd"] = cmd;
  doc["value"] = value;
  String body;
  serializeJson(doc, body);

  String url = String(HOSTED_BASE_URL) + "/spotify-cmd";
  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  http.end();

  Serial.print("postSpotifyCommand: ");
  Serial.print(cmd);
  Serial.print(" value=");
  Serial.print(value);
  Serial.print(" -> HTTP ");
  Serial.println(code);
  return code == HTTP_CODE_OK;  // 200
}

// ---------------------------------------------------------------- drawing

void spotifyDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  ensureLoaded();
  clearHitRects();
  g_drawCount++;

  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("Spotify");

  if (!g_state.playing) {
    // Nothing playing on the phone.
    Ui::textCentered(0, 300, Ui::W, "Nothing playing on your phone", 2);
    if (g_state.lastError.length() > 0 &&
        g_state.lastError != "phone not playing") {
      Ui::textCentered(0, 336, Ui::W, g_state.lastError, 1);
    }
    g_refreshRect = {170, 390, 200, 56};
    Ui::button(g_refreshRect.x, g_refreshRect.y, g_refreshRect.w,
               g_refreshRect.h, "Refresh");
    Ui::footerHint("Play something on your phone, then Refresh");
    Ui::refresh(g_drawCount % 4 == 0);  // full refresh every 4th redraw
    return;
  }

  // --- Now Playing ------------------------------------------------------
  int16_t y = 100;
  int lines = Ui::textWrapped(kMargin, y, kContentW, g_state.current.title, 3);
  y += lines * (8 * 3 + 4) + 8;
  Ui::text(kMargin, y, g_state.current.artist, 2);
  y += 40;

  // Progress bar + elapsed / total.
  Ui::progressBar(kMargin, y, kContentW, 14,
                  g_state.current.durationSec > 0
                      ? (float)g_state.positionSec / g_state.current.durationSec
                      : 0.0f);
  y += 26;
  Ui::text(kMargin, y, formatSecs(g_state.positionSec), 2);
  String total = formatSecs(g_state.current.durationSec);
  Ui::text(Ui::W - kMargin - (int16_t)total.length() * Ui::charWidth(2),
           y, total, 2);
  y += 44;

  // Transport: Prev | big Play/Pause | Next.
  g_prevRect = {kMargin, y, 110, 64};
  g_playPauseRect = {167, y - 10, 206, 84};  // big centre button
  g_nextRect = {405, y, 110, 64};
  Ui::button(g_prevRect.x, g_prevRect.y, g_prevRect.w, g_prevRect.h, "|<");
  Ui::button(g_playPauseRect.x, g_playPauseRect.y, g_playPauseRect.w,
             g_playPauseRect.h, g_state.playing ? "Pause" : "Play", true);
  Ui::button(g_nextRect.x, g_nextRect.y, g_nextRect.w, g_nextRect.h, ">|");
  y += 110;

  // Volume: - | Volume NN% | +.
  g_volDownRect = {kMargin, y, 80, 56};
  g_volUpRect = {Ui::W - kMargin - 80, y, 80, 56};
  Ui::button(g_volDownRect.x, g_volDownRect.y, g_volDownRect.w,
             g_volDownRect.h, "-");
  Ui::textCentered(0, y + 18, Ui::W,
                   "Volume " + String(g_state.volume) + "%", 2);
  Ui::button(g_volUpRect.x, g_volUpRect.y, g_volUpRect.w, g_volUpRect.h, "+");
  y += 84;

  // --- Queue (up next) ---------------------------------------------------
  Ui::hline(kMargin, y, kContentW);
  y += 14;
  Ui::text(kMargin, y, "Up next", 2, true);
  y += 34;

  int shown = 0;
  for (size_t i = 0; i < g_state.queue.size() && shown < kMaxQueueRows; i++) {
    const SpotifyTrack &t = g_state.queue[i];
    HitRect row = {kMargin, y, kContentW, kQueueRowH};
    Ui::rect(row.x, row.y, row.w, row.h, false);
    String line1 = t.title;
    if (t.artist.length() > 0) line1 += " - " + t.artist;
    Ui::text(kMargin + 10, y + 8, line1, 2);
    if (t.durationSec > 0) {
      String dur = formatSecs(t.durationSec);
      Ui::text(Ui::W - kMargin - 10 - (int16_t)dur.length() * Ui::charWidth(2),
               y + 26, dur, 1);
    }
    g_queueHits.push_back({row, (int)i});
    y += kQueueRowH + 8;
    shown++;
  }
  if (g_state.queue.empty()) {
    Ui::text(kMargin, y, "Queue is empty", 1);
  }

  Ui::footerHint("Tap a song to skip to it");
  Ui::refresh(g_drawCount % 4 == 0);  // full refresh every 4th redraw
}

// ---------------------------------------------------------------- taps

bool spotifyTap(int16_t x, int16_t y) {
  ensureLoaded();

  // Queue item tap -> skip to that track.
  for (const QueueHit &hit : g_queueHits) {
    if (hit.rect.contains(x, y)) {
      if (!postSpotifyCommand("skip_to", hit.index)) {
        g_state.lastError = "relay unavailable";
        Ui::toast("Command failed");
        return true;
      }
      // Optimistic local update: that track is now playing, and the
      // queue drops it and everything before it.
      g_state.current = g_state.queue[hit.index];
      g_state.queue.erase(g_state.queue.begin(),
                          g_state.queue.begin() + hit.index + 1);
      g_state.positionSec = 0;
      g_state.playing = true;
      persistState();
      return true;
    }
  }

  if (g_playPauseRect.contains(x, y)) {
    const String cmd = g_state.playing ? "pause" : "play";
    if (!postSpotifyCommand(cmd, 0)) {
      g_state.lastError = "relay unavailable";
      Ui::toast("Command failed");
      return true;
    }
    g_state.playing = !g_state.playing;
    persistState();
    return true;
  }

  if (g_prevRect.contains(x, y)) {
    if (!postSpotifyCommand("prev", 0)) {
      g_state.lastError = "relay unavailable";
      Ui::toast("Command failed");
    }
    return true;
  }

  if (g_nextRect.contains(x, y)) {
    if (!postSpotifyCommand("next", 0)) {
      g_state.lastError = "relay unavailable";
      Ui::toast("Command failed");
    }
    return true;
  }

  if (g_volDownRect.contains(x, y) || g_volUpRect.contains(x, y)) {
    int newVol = g_state.volume +
                 (g_volUpRect.contains(x, y) ? kVolumeStep : -kVolumeStep);
    newVol = clampInt(newVol, 0, 100);
    if (newVol == g_state.volume) return true;  // already at the limit
    if (!postSpotifyCommand("volume", newVol)) {
      g_state.lastError = "relay unavailable";
      Ui::toast("Command failed");
      return true;
    }
    g_state.volume = newVol;
    persistState();
    return true;
  }

  if (g_refreshRect.contains(x, y)) {
    // NOT handled here: the caller owns the hosted fetch. Returning
    // false lets the caller re-fetch the hosted JSON and call
    // spotifyUpdateFromHosted(parseSpotifyJson(...)).
    return false;
  }

  return false;
}

}  // namespace eink
