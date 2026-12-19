//
// ota_update.cpp — Settings -> Software update. See ota_update.h
// for the manifest format and the never-brick rules.
//

#include "ota_update.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Update.h>
#include <WiFi.h>
#if __has_include(<mbedtls/sha256.h>)
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#define EINK_HAVE_MBEDTLS_SHA256 1
#else
// Newer Arduino cores (the esp32-s3 logic env) no longer export
// mbedtls/sha256.h to sketches; the device env (core 2.0.14) does.
// Fall back to the small FIPS 180-4 implementation below so the
// checksum check works identically in both builds.
#define EINK_HAVE_MBEDTLS_SHA256 0
#endif

#include <string.h>

#include "config.h"
#include "ui.h"
#include "wifi_setup.h"

namespace eink {
namespace {

enum class OtaState {
  IDLE,        // not checked yet this visit
  UP_TO_DATE,  // checked: manifest version <= installed
  AVAILABLE,   // checked: newer version ready to install
  ERROR,       // check or install failed; message shown, retryable
};

OtaState g_state = OtaState::IDLE;
String g_message;       // error / status detail
String g_newVersion;    // manifest version (AVAILABLE / UP_TO_DATE)
String g_notes;         // manifest release notes
String g_binUrl;        // resolved .bin URL (AVAILABLE)
String g_sha256;        // manifest sha256 hex, "" if absent

// Last draw context, for progress redraws during blocking work.
String g_timeStr;
uint8_t g_batteryPct = 100;
bool g_wifi = false;

// Buttons (shared by draw + tap).
const int16_t kBtnX = 12;
const int16_t kBtnW = Ui::W - 24;
const int16_t kBtnH = 60;
int16_t primaryBtnY() { return Ui::H - Ui::NAV_BAR_H - 2 * kBtnH - 32; }
int16_t backBtnY() { return Ui::H - Ui::NAV_BAR_H - kBtnH - 16; }

bool inBtn(int16_t x, int16_t y, int16_t btnY) {
  return x >= kBtnX && x < kBtnX + kBtnW && y >= btnY && y < btnY + kBtnH;
}

String primaryLabel() {
  switch (g_state) {
    case OtaState::AVAILABLE: return "Install update " + g_newVersion;
    case OtaState::UP_TO_DATE: return "Check again";
    case OtaState::ERROR: return "Try again";
    default: return "Check for updates";
  }
}

void drawProgress(const String &title, const String &detail, float frac,
                  bool showBar) {
  Ui::clear();
  Ui::statusBar(g_timeStr, g_batteryPct, g_wifi);
  Ui::header("Software update");
  int16_t y = Ui::CONTENT_Y + 80;
  Ui::textCentered(0, y, Ui::W, title, 3, true);
  y += 56;
  if (detail.length() > 0) {
    y += Ui::textWrapped(24, y, Ui::W - 48, detail, 2, 26) * 26 + 16;
  }
  if (showBar) {
    Ui::progressBar(24, y, Ui::W - 48, 24, frac);
    y += 40;
    Ui::textCentered(0, y, Ui::W,
                     String((int)(frac * 100.0f + 0.5f)) + "%", 3, true);
  }
  Ui::refresh(false);
}

// Dotted-number version compare: -1 / 0 / 1 for a <==> b.
// Non-numeric suffixes are ignored ("1.0.1-beta" == "1.0.1").
int compareVersions(const String &a, const String &b) {
  int ia = 0, ib = 0;
  while (ia < (int)a.length() || ib < (int)b.length()) {
    long na = 0, nb = 0;
    while (ia < (int)a.length() && a[ia] >= '0' && a[ia] <= '9')
      na = na * 10 + (a[ia++] - '0');
    while (ib < (int)b.length() && b[ib] >= '0' && b[ib] <= '9')
      nb = nb * 10 + (b[ib++] - '0');
    if (na != nb) return na < nb ? -1 : 1;
    while (ia < (int)a.length() && a[ia] != '.') ia++;
    while (ib < (int)b.length() && b[ib] != '.') ib++;
    if (ia < (int)a.length()) ia++;  // skip '.'
    if (ib < (int)b.length()) ib++;
  }
  return 0;
}

bool hostedUrlIsPlaceholder() {
  return String(HOSTED_BASE_URL).indexOf("example.com") >= 0;
}

// Join HOSTED_BASE_URL + path, tolerating a trailing slash on the
// base (config.h ships without one; a locally edited one might).
String hostedUrl(const String &path) {
  String base = HOSTED_BASE_URL;
  while (base.endsWith("/")) base.remove(base.length() - 1);
  if (path.startsWith("/")) return base + path;
  return base + "/" + path;
}

bool ensureWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  drawProgress("Connecting to WiFi...", "Using a saved network.", 0, false);
  bool ok = wifiSetupConnectSaved();
  g_wifi = WiFi.status() == WL_CONNECTED;
  return ok;
}

void setError(const String &msg) {
  g_state = OtaState::ERROR;
  g_message = msg;
  Serial.print("[ota] error: ");
  Serial.println(msg);
}

// Fetch + parse the manifest. Sets g_state/g_*; never downloads
// the .bin itself.
void checkForUpdate() {
  g_message = "";
  g_newVersion = "";
  g_notes = "";
  g_binUrl = "";
  g_sha256 = "";
  if (hostedUrlIsPlaceholder()) {
    setError("No update server set yet. HOSTED_BASE_URL in "
             "src/config.h is still the example.com placeholder.");
    return;
  }
  if (!ensureWifi()) {
    setError("No WiFi. Connect to a saved network (Las Vegas / "
             "Rexburg) and try again.");
    return;
  }
  drawProgress("Checking...", "Asking the update server.", 0, false);
  String url = hostedUrl(FIRMWARE_MANIFEST_PATH);
  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(url)) {
    setError("Could not open " + url);
    return;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    setError("Update check failed (HTTP " + String(code) +
             "). The manifest may not be published yet at " +
             String(FIRMWARE_MANIFEST_PATH) + ".");
    return;
  }
  String body = http.getString();
  http.end();

  JsonDocument doc;
  if (deserializeJson(doc, body)) {
    setError("The update manifest is not valid JSON.");
    return;
  }
  g_newVersion = doc["version"] | "";
  String binUrl = doc["url"] | "";
  g_notes = doc["notes"] | "";
  if (g_notes.length() > 320) g_notes = g_notes.substring(0, 317) + "...";
  g_sha256 = doc["sha256"] | "";
  g_sha256.trim();
  g_sha256.toLowerCase();
  if (g_newVersion.length() == 0 || binUrl.length() == 0) {
    setError("The update manifest is missing \"version\" or \"url\".");
    return;
  }
  g_binUrl = (binUrl.startsWith("http://") || binUrl.startsWith("https://"))
                 ? binUrl
                 : hostedUrl(binUrl);
  if (compareVersions(g_newVersion, FIRMWARE_VERSION) > 0) {
    g_state = OtaState::AVAILABLE;
    Serial.print("[ota] update available: ");
    Serial.println(g_newVersion);
  } else {
    g_state = OtaState::UP_TO_DATE;
    Serial.println("[ota] up to date");
  }
}

// --- sha256: mbedtls where the core exports it (device build),
// --- FIPS 180-4 fallback where it does not (logic build) ---
struct Sha256 {
  bool active = false;
#if EINK_HAVE_MBEDTLS_SHA256
  mbedtls_sha256_context ctx;
  void begin() {
    mbedtls_sha256_init(&ctx);
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    mbedtls_sha256_starts(&ctx, 0);
#else
    mbedtls_sha256_starts_ret(&ctx, 0);
#endif
    active = true;
  }
  void update(const uint8_t *data, size_t len) {
    if (!active) return;
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    mbedtls_sha256_update(&ctx, data, len);
#else
    mbedtls_sha256_update_ret(&ctx, data, len);
#endif
  }
  void finish(uint8_t digest[32]) {
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    mbedtls_sha256_finish(&ctx, digest);
#else
    mbedtls_sha256_finish_ret(&ctx, digest);
#endif
    mbedtls_sha256_free(&ctx);
    active = false;
  }
  void cancel() {
    if (active) mbedtls_sha256_free(&ctx);
    active = false;
  }
#else
  uint32_t h[8];
  uint64_t totalLen = 0;
  uint8_t block[64];
  size_t blockLen = 0;
  static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
  void compress(const uint8_t *p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b,
        0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
        0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7,
        0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
        0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152,
        0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
        0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
        0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
      w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
             ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5],
             g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + s1 + ch + k[i] + w[i];
      uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = s0 + maj;
      hh = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  void begin() {
    static const uint32_t kInit[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                      0xa54ff53a, 0x510e527f, 0x9b05688c,
                                      0x1f83d9ab, 0x5be0cd19};
    memcpy(h, kInit, sizeof(h));
    totalLen = 0;
    blockLen = 0;
    active = true;
  }
  void update(const uint8_t *data, size_t len) {
    if (!active) return;
    totalLen += len;
    while (len > 0) {
      size_t take = 64 - blockLen;
      if (take > len) take = len;
      memcpy(block + blockLen, data, take);
      blockLen += take;
      data += take;
      len -= take;
      if (blockLen == 64) {
        compress(block);
        blockLen = 0;
      }
    }
  }
  void finish(uint8_t digest[32]) {
    uint64_t bits = totalLen * 8;
    uint8_t pad = 0x80;
    // Feed padding through update() but keep totalLen for the
    // length field: save/restore around it.
    uint64_t saved = totalLen;
    update(&pad, 1);
    uint8_t zero = 0;
    while (blockLen != 56) update(&zero, 1);
    uint8_t lenBuf[8];
    for (int i = 0; i < 8; i++) lenBuf[i] = (uint8_t)(bits >> (56 - 8 * i));
    update(lenBuf, 8);
    totalLen = saved;
    for (int i = 0; i < 8; i++) {
      digest[i * 4] = (uint8_t)(h[i] >> 24);
      digest[i * 4 + 1] = (uint8_t)(h[i] >> 16);
      digest[i * 4 + 2] = (uint8_t)(h[i] >> 8);
      digest[i * 4 + 3] = (uint8_t)(h[i]);
    }
    active = false;
  }
  void cancel() { active = false; }
#endif
  String finishHex() {
    uint8_t digest[32];
    finish(digest);
    static const char *kHex = "0123456789abcdef";
    String out;
    out.reserve(64);
    for (int i = 0; i < 32; i++) {
      out += kHex[digest[i] >> 4];
      out += kHex[digest[i] & 0x0F];
    }
    return out;
  }
};

// Download + apply the manifest .bin. On success this reboots and
// never returns; on any failure the old firmware stays bootable.
void installUpdate() {
  if (!ensureWifi()) {
    setError("WiFi dropped before the download. Nothing was "
             "changed; try again on a saved network.");
    return;
  }
  drawProgress("Downloading " + g_newVersion + "...",
               "Keep the device on. Do not press power.", 0, true);
  HTTPClient http;
  http.setTimeout(FETCH_TIMEOUT_MS);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(g_binUrl)) {
    setError("Could not open the firmware download URL.");
    return;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    setError("Download failed (HTTP " + String(code) +
             "). Nothing was changed.");
    return;
  }
  int total = http.getSize();  // -1 if the server sent no length
  WiFiClient *stream = http.getStreamPtr();
  if (!stream) {
    http.end();
    setError("Download stream unavailable. Nothing was changed.");
    return;
  }
  size_t updateSize =
      total > 0 ? (size_t)total : (size_t)UPDATE_SIZE_UNKNOWN;
  if (!Update.begin(updateSize)) {
    http.end();
    setError("Could not start the update (image too large for an "
             "OTA slot, or no OTA partition). Error " +
             String(Update.getError()) + ". Nothing was changed.");
    return;
  }

  Sha256 sha;
  if (g_sha256.length() > 0) sha.begin();
  uint8_t buf[4096];
  size_t written = 0;
  bool firstChunk = true;
  bool failed = false;
  String failMsg;
  int lastShownPct = -1;
  uint32_t lastDataMs = millis();

  while (total < 0 || written < (size_t)total) {
    if (!stream->connected() && stream->available() == 0) break;
    size_t avail = stream->available();
    if (avail == 0) {
      if (millis() - lastDataMs > 30000) {
        failed = true;
        failMsg = "Download stalled for 30 seconds.";
        break;
      }
      delay(5);
      continue;
    }
    size_t want = avail < sizeof(buf) ? avail : sizeof(buf);
    int got = stream->readBytes(buf, want);
    if (got <= 0) continue;
    lastDataMs = millis();
    if (firstChunk) {
      firstChunk = false;
      if (buf[0] != 0xE9) {  // ESP32 app image magic
        failed = true;
        failMsg = "Downloaded file is not an ESP32 firmware image.";
        break;
      }
    }
    sha.update(buf, (size_t)got);
    if (Update.write(buf, (size_t)got) != (size_t)got) {
      failed = true;
      failMsg = "Writing the update failed (error " +
                String(Update.getError()) + ").";
      break;
    }
    written += (size_t)got;
    if (total > 0) {
      int pct = (int)(written * 100 / (size_t)total);
      if (pct >= lastShownPct + 5 || pct == 100) {
        lastShownPct = pct;
        drawProgress("Downloading " + g_newVersion + "...",
                     "Keep the device on. Do not press power.",
                     (float)written / (float)total, true);
      }
    }
  }
  http.end();

  if (!failed && total > 0 && written != (size_t)total) {
    failed = true;
    failMsg = "Download was incomplete (" + String(written) + " of " +
              String(total) + " bytes).";
  }
  if (!failed && written == 0) {
    failed = true;
    failMsg = "Download was empty.";
  }
  if (!failed && g_sha256.length() > 0) {
    String actual = sha.finishHex();
    if (actual != g_sha256) {
      failed = true;
      failMsg = "Checksum mismatch — the download does not match "
                "the manifest sha256, so it was thrown away.";
      Serial.print("[ota] sha256 mismatch: got ");
      Serial.println(actual);
    }
  } else {
    sha.cancel();
  }

  if (failed) {
    Update.abort();  // boot partition untouched: old firmware runs
    setError(failMsg + " Nothing was changed; the current "
                       "firmware is still installed.");
    return;
  }
  drawProgress("Installing...", "Verifying and finishing up.", 1, true);
  if (!Update.end(true)) {
    setError("Update verification failed (error " +
             String(Update.getError()) +
             "). Nothing was changed; the current firmware is "
             "still installed.");
    return;
  }
  drawProgress("Update installed",
               "Rebooting into version " + g_newVersion + "...", 1,
               false);
  Serial.print("[ota] installed ");
  Serial.print(g_newVersion);
  Serial.println(", rebooting");
  delay(1500);
  ESP.restart();
}

}  // namespace

void otaDraw(const String &timeStr, uint8_t batteryPct, bool wifiConnected) {
  g_timeStr = timeStr;
  g_batteryPct = batteryPct;
  g_wifi = wifiConnected;
  Ui::clear();
  Ui::statusBar(timeStr, batteryPct, wifiConnected);
  Ui::header("Software update");
  int16_t y = Ui::CONTENT_Y + 70;
  Ui::text(12, y, "Installed version", 2);
  String cur = FIRMWARE_VERSION;
  Ui::text(Ui::W - 12 - (int16_t)cur.length() * Ui::charWidth(2), y, cur,
           2, true);
  y += 40;
  Ui::hline(12, y, Ui::W - 24);
  y += 24;

  switch (g_state) {
    case OtaState::IDLE:
      y += Ui::textWrapped(12, y, Ui::W - 24,
                           "Check the hosted page for a newer "
                           "firmware. Updates download over WiFi "
                           "and install without a cable.",
                           2, 26) * 26 + 12;
      y += Ui::textWrapped(12, y, Ui::W - 24,
                           "Plug in or charge first if the battery "
                           "is low.", 1, 18) * 18;
      break;
    case OtaState::UP_TO_DATE:
      Ui::textCentered(0, y, Ui::W, "You're up to date", 3, true);
      y += 48;
      Ui::textCentered(0, y, Ui::W,
                       "Latest version is " + g_newVersion + ".", 2);
      break;
    case OtaState::AVAILABLE:
      Ui::textCentered(0, y, Ui::W, "Update available", 3, true);
      y += 48;
      Ui::textCentered(0, y, Ui::W,
                       String(FIRMWARE_VERSION) + "  ->  " + g_newVersion,
                       2, true);
      y += 40;
      if (g_notes.length() > 0)
        y += Ui::textWrapped(12, y, Ui::W - 24, g_notes, 2, 26) * 26 + 12;
      y += Ui::textWrapped(
               12, y, Ui::W - 24,
               g_sha256.length() > 0
                   ? "The download is checksum-verified before it "
                     "is installed. The device reboots when done."
                   : "No checksum in the manifest for this update. "
                     "The device reboots when done.",
               1, 18) * 18;
      break;
    case OtaState::ERROR:
      Ui::textCentered(0, y, Ui::W, "Update problem", 3, true);
      y += 48;
      Ui::textWrapped(12, y, Ui::W - 24, g_message, 2, 26);
      break;
  }

  Ui::button(kBtnX, primaryBtnY(), kBtnW, kBtnH, primaryLabel(),
             g_state == OtaState::AVAILABLE);
  Ui::button(kBtnX, backBtnY(), kBtnW, kBtnH, "Back to Settings");
  Ui::refresh(false);
}

int otaTap(int16_t x, int16_t y) {
  if (inBtn(x, y, backBtnY())) return 2;
  if (!inBtn(x, y, primaryBtnY())) return 0;
  if (g_state == OtaState::AVAILABLE) {
    installUpdate();  // reboots on success
  } else {
    checkForUpdate();
  }
  return 1;
}

}  // namespace eink
