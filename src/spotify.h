#pragma once
//
// spotify.h — Spotify remote: Now Playing + queue ONLY (no playlists).
//
// DATA FLOW (read-only from the device's point of view):
//   The hosted page (which the assistant updates) carries now-playing +
//   queue in its JSON under "spotify":
//     "spotify": {"playing":true,
//                 "track":{"title":"…","artist":"…","duration_sec":210},
//                 "position_sec":42, "volume":50,
//                 "queue":[{"title":"…","artist":"…","duration_sec":180}]}
//   The main loop fetches the hosted JSON, calls parseSpotifyJson() on
//   it, and hands the result to spotifyUpdateFromHosted(). The device
//   NEVER talks to Spotify directly and holds no Spotify credentials.
//
// COMMANDS (play / pause / skip / volume / skip-to):
//   Commands are sent back via HTTP POST to
//   HOSTED_BASE_URL + "/spotify-cmd" with a small JSON body:
//     {"cmd":"play"|"pause"|"next"|"prev"|"volume"|"skip_to", "value":<int>}
//   (value = new volume 0-100 for "volume", queue index for "skip_to",
//   0 for the rest.)
//
// *** SERVER-SIDE RELAY TODO — NOT IN THIS REPO ***
//   Nothing in this firmware receives that POST or drives Spotify.
//   The server side of the relay (an endpoint at /spotify-cmd that
//   accepts the POST and issues the matching Spotify Web API call
//   from the phone/account side) still has to be built. Until it
//   exists, postSpotifyCommand() sends the command and gets no 200
//   back (or no reply at all), so taps report "Command failed" and
//   nothing plays/pauses/skips. The screen itself still works for
//   DISPLAY: as long as the hosted JSON is updated, Now Playing and
//   the queue render correctly. See README.md (relay TODO).
//
// STATE:
//   A local SpotifyState is kept in this module, updated from parsed
//   hosted JSON, and persisted with Store::saveJson("spotify", ...)
//   (volume lives in the SpotifyState, NOT in Settings). While a
//   track is playing, spotifyTick() (call ~once/sec from loop())
//   advances positionSec locally so the progress bar moves between
//   hosted fetches.
//
// TAPS:
//   spotifyTap() handles play/pause, prev, next, volume -/+, and
//   queue-item taps (skip to that track). The Refresh button shown
//   when nothing is playing is NOT handled here: spotifyTap()
//   returns false for it, and the caller should re-fetch the hosted
//   JSON and call spotifyUpdateFromHosted(parseSpotifyJson(...)).
//
// No display.* / GxEPD2 calls here — all drawing goes through Ui::.
//

#include <Arduino.h>
#include "types.h"

namespace eink {

// Parse the "spotify" object out of a hosted-JSON string.
// Empty / invalid JSON, or a missing "spotify" object, returns a
// state with playing=false and lastError set.
SpotifyState parseSpotifyJson(const String &json);

// Replace the local state with freshly parsed hosted data and
// persist it (Store::saveJson("spotify", ...)).
void spotifyUpdateFromHosted(const SpotifyState &s);

// Current local state (loads the last persisted state on first use).
SpotifyState spotifyState();

// Call ~once per second from loop(): advances positionSec while a
// track is playing (clamped at the track duration).
void spotifyTick();

// Draw the Now Playing screen (or the "Nothing playing" screen).
void spotifyDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected);

// Handle a tap. Returns true if the tap hit a control this module
// owns (play/pause, prev, next, volume, queue item). Returns false
// for the Refresh button (caller re-fetches hosted data) and for
// taps that hit nothing.
bool spotifyTap(int16_t x, int16_t y);

// POST {"cmd":cmd,"value":value} to HOSTED_BASE_URL + "/spotify-cmd".
// Returns true only on HTTP 200. See the relay TODO at the top of
// this header: without the server side, this sends but nothing acts.
bool postSpotifyCommand(const String &cmd, int value);

// Format seconds as "M:SS", e.g. 204 -> "3:24".
String formatSecs(int secs);

}  // namespace eink
