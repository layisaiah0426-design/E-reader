// wifi_setup.cpp — Hotspot WiFi setup web page (first-time setup).
// See wifi_setup.h for the behaviour, captive-portal and security notes.
// Captive-portal DNS IS included (DNSServer, ESP32 Arduino core).

#include "wifi_setup.h"

#include <DNSServer.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <cstring>
#include <vector>

#include "config.h"
#include "ui.h"

namespace eink {
namespace {

// ---------------------------------------------------------------- constants
const char kPrefsNamespace[] = "eink-wifi";
const char kKeySsid1[] = "ssid1";
const char kKeyPass1[] = "pass1";
const char kKeySsid2[] = "ssid2";
const char kKeyPass2[] = "pass2";

const uint16_t kWebPort = 80;
const uint16_t kDnsPort = 53;
const uint32_t kRestartDelayMs = 2000;   // let the confirmation page flush
const uint32_t kConnectTimeoutMs = 15000;

// ---------------------------------------------------------------- state
WebServer server(kWebPort);
DNSServer dnsServer;
bool g_running = false;        // AP + server up
bool g_saved = false;          // credentials saved, restart pending
uint32_t g_savedAtMs = 0;      // millis() when the save happened
String g_error;                // validation error shown on the form, if any

struct ScannedNet {
  String ssid;
  int32_t rssi = 0;
  bool encrypted = false;
};
std::vector<ScannedNet> g_scan;  // cached scan, strongest first

// ---------------------------------------------------------------- helpers
String htmlEscape(const String &s) {
  String out;
  out.reserve(s.length());
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '&') out += "&amp;";
    else if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else if (c == '"') out += "&quot;";
    else if (c == '\'') out += "&#39;";
    else out += c;
  }
  return out;
}

// Run one WiFi scan and cache the list: unique non-empty SSIDs,
// strongest first. scanNetworks() already returns strongest first;
// dedup keeps the first (strongest) entry per SSID.
void runScan() {
  g_scan.clear();
  Serial.println("[wifi-setup] Scanning for networks...");
  int n = WiFi.scanNetworks(false);  // blocking scan
  if (n < 0) {
    Serial.println("[wifi-setup] Scan failed");
    return;
  }
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length() == 0) continue;  // hidden network: use manual field
    bool seen = false;
    for (const auto &net : g_scan) {
      if (net.ssid == ssid) { seen = true; break; }
    }
    if (seen) continue;
    ScannedNet net;
    net.ssid = ssid;
    net.rssi = WiFi.RSSI(i);
    net.encrypted = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    g_scan.push_back(net);
  }
  Serial.printf("[wifi-setup] Scan found %d network(s)\n", (int)g_scan.size());
}

String signalBars(int32_t rssi) {
  if (rssi >= -50) return "▂▄▆█";
  if (rssi >= -60) return "▂▄▆";
  if (rssi >= -70) return "▂▄";
  return "▂";
}

// One network's radio-button row. `field` is the form field name
// ("ssid1" / "ssid2"); `checked` pre-selects the strongest network
// for the first slot only.
String networkOptions(const char *field, bool checkFirst) {
  String out;
  for (size_t i = 0; i < g_scan.size(); i++) {
    const ScannedNet &net = g_scan[i];
    out += "<label><input type=\"radio\" name=\"";
    out += field;
    out += "\" value=\"";
    out += htmlEscape(net.ssid);
    out += "\"";
    if (checkFirst && i == 0) out += " checked";
    out += "> ";
    out += htmlEscape(net.ssid);
    out += " ";
    out += signalBars(net.rssi);
    out += " (";
    out += String(net.rssi);
    out += " dBm)";
    if (net.encrypted) out += " 🔒";
    out += "</label><br>\n";
  }
  if (g_scan.empty()) {
    out += "<p><i>No networks found. Type the SSID below, or tap Rescan.</i></p>\n";
  }
  return out;
}

String pageHead(const String &title) {
  String h;
  h += "<!DOCTYPE html><html><head><meta charset=\"utf-8\">";
  h += "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">";
  h += "<title>" + htmlEscape(title) + "</title>";
  h += "<style>body{font-family:sans-serif;max-width:480px;margin:1em auto;"
       "padding:0 1em;line-height:1.4}input[type=text],input[type=password]"
       "{width:100%;padding:.5em;margin:.2em 0 .8em;box-sizing:border-box}"
       "button{padding:.7em 1.5em;font-size:1em}label{display:block;margin:.2em 0}"
       ".status{color:#555;font-size:.9em}.err{color:#b00;font-weight:bold}"
       "fieldset{margin:1em 0}</style></head><body>\n";
  h += "<p class=\"status\">Device: E-ink Display &mdash; LILYGO T5 S3 Pro Lite</p>\n";
  return h;
}

// Read the saved SSIDs (not passwords) for a hint on the form.
String savedSsidHint() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) return "";
  String s1 = prefs.getString(kKeySsid1, "");
  String s2 = prefs.getString(kKeySsid2, "");
  prefs.end();
  if (s1.length() == 0 && s2.length() == 0) return "";
  String hint = "<p class=\"status\">Already saved: ";
  if (s1.length() > 0) hint += htmlEscape(s1);
  if (s2.length() > 0) hint += " + " + htmlEscape(s2);
  hint += " (saving here replaces them).</p>\n";
  return hint;
}

void handleRoot() {
  String page = pageHead("E-ink Display — WiFi Setup");
  page += "<h1>WiFi Setup</h1>\n";
  if (g_error.length() > 0) {
    page += "<p class=\"err\">" + htmlEscape(g_error) + "</p>\n";
    g_error = "";
  }
  page += savedSsidHint();
  page += "<form method=\"POST\" action=\"/save\">\n";

  page += "<fieldset><legend>Network 1 (required)</legend>\n";
  page += networkOptions("ssid1", true);
  page += "<label>Or type the SSID manually:<br>"
          "<input type=\"text\" name=\"ssid1_manual\" placeholder=\"SSID\"></label>\n";
  page += "<label>Password:<br>"
          "<input type=\"password\" name=\"pass1\" placeholder=\"WiFi password\"></label>\n";
  page += "</fieldset>\n";

  page += "<fieldset><legend>Network 2 — Rexburg apartment (optional)</legend>\n";
  page += networkOptions("ssid2", false);
  page += "<label>Or type the SSID manually:<br>"
          "<input type=\"text\" name=\"ssid2_manual\" placeholder=\"SSID\"></label>\n";
  page += "<label>Password:<br>"
          "<input type=\"password\" name=\"pass2\" placeholder=\"WiFi password\"></label>\n";
  page += "</fieldset>\n";

  page += "<button type=\"submit\">Save &amp; Restart</button>\n";
  page += "</form>\n";
  page += "<p><a href=\"/rescan\">Rescan for networks</a></p>\n";
  page += "<p class=\"status\">After saving, the device restarts — "
          "reconnect your phone to your home WiFi.</p>\n";
  page += "</body></html>\n";
  server.send(200, "text/html", page);
}

void handleRescan() {
  runScan();
  server.sendHeader("Location", "/");
  server.send(302, "text/plain", "");
}

// Pick the SSID for one slot: the manual field wins if filled in,
// otherwise the chosen radio button.
String pickSsid(const char *radioArg, const char *manualArg) {
  String manual = server.arg(manualArg);
  manual.trim();
  if (manual.length() > 0) return manual;
  String picked = server.arg(radioArg);
  picked.trim();
  return picked;
}

void handleSave() {
  String ssid1 = pickSsid("ssid1", "ssid1_manual");
  String pass1 = server.arg("pass1");
  String ssid2 = pickSsid("ssid2", "ssid2_manual");
  String pass2 = server.arg("pass2");
  ssid2.trim();

  if (ssid1.length() == 0) {
    g_error = "Please pick a network (or type an SSID) for Network 1.";
    handleRoot();
    return;
  }
  if (ssid1 == ssid2 && ssid2.length() > 0) {
    g_error = "Network 1 and Network 2 are the same — pick a different second network or leave it blank.";
    handleRoot();
    return;
  }

  // Store ONLY in Preferences. Passwords are never logged or sent
  // anywhere else.
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false)) {
    g_error = "Could not open storage — please try again.";
    handleRoot();
    return;
  }
  prefs.putString(kKeySsid1, ssid1);
  prefs.putString(kKeyPass1, pass1);
  if (ssid2.length() > 0) {
    prefs.putString(kKeySsid2, ssid2);
    prefs.putString(kKeyPass2, pass2);
  } else {
    prefs.remove(kKeySsid2);
    prefs.remove(kKeyPass2);
  }
  prefs.end();

  Serial.print("[wifi-setup] Saved network 1: ");
  Serial.println(ssid1);
  if (ssid2.length() > 0) {
    Serial.print("[wifi-setup] Saved network 2: ");
    Serial.println(ssid2);
  }
  g_saved = true;
  g_savedAtMs = millis();

  String page = pageHead("Saved — E-ink Display");
  page += "<h1>Saved &mdash; restarting</h1>\n";
  page += "<p>Saved <b>" + htmlEscape(ssid1) + "</b>";
  if (ssid2.length() > 0) page += " and <b>" + htmlEscape(ssid2) + "</b>";
  page += ".</p>\n";
  page += "<p>Reconnect to your home WiFi &mdash; the EINK-SETUP hotspot is going away.</p>\n";
  page += "</body></html>\n";
  server.send(200, "text/html", page);
}

void handleNotFound() {
  // Minimal captive portal: any unknown path (including the phone's
  // connectivity-check URLs) redirects to the setup page.
  server.sendHeader("Location", "/");
  server.send(302, "text/plain", "");
}

}  // namespace

// ---------------------------------------------------------------- public API

void wifiSetupBegin() {
  if (g_running) return;

  Serial.println("[wifi-setup] Starting setup mode");
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);

  IPAddress apIp(192, 168, 4, 1);
  IPAddress gateway(192, 168, 4, 1);
  IPAddress subnet(255, 255, 255, 0);
  WiFi.softAPConfig(apIp, gateway, subnet);
  // Open AP: SETUP_AP_PASS is "" per config.h.
  bool apOk = (strlen(SETUP_AP_PASS) == 0)
                  ? WiFi.softAP(SETUP_AP_SSID)
                  : WiFi.softAP(SETUP_AP_SSID, SETUP_AP_PASS);
  if (!apOk) {
    Serial.println("[wifi-setup] ERROR: softAP failed");
    return;
  }
  Serial.print("[wifi-setup] AP up: ");
  Serial.print(SETUP_AP_SSID);
  Serial.print(" @ ");
  Serial.println(WiFi.softAPIP());

  // Captive-portal DNS: every hostname resolves to the AP address.
  dnsServer.start(kDnsPort, "*", WiFi.softAPIP());

  runScan();

  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/rescan", HTTP_GET, handleRescan);
  server.onNotFound(handleNotFound);
  server.begin();
  g_running = true;

  // Device screen notice (the main sketch owns the screen otherwise).
  Ui::clear();
  Ui::header("Setup mode");
  Ui::textWrapped(10, 60, Ui::W - 20,
                  "Setup mode — join EINK-SETUP on your phone", 2);
  Ui::textWrapped(10, 140, Ui::W - 20,
                  "Open the setup page and pick your WiFi network.", 2);
  Ui::refresh();
}

void wifiSetupLoop() {
  if (!g_running) return;
  dnsServer.processNextRequest();
  server.handleClient();
  if (g_saved && millis() - g_savedAtMs >= kRestartDelayMs) {
    Serial.println("[wifi-setup] Stopping AP and restarting");
    server.stop();
    dnsServer.stop();
    WiFi.softAPdisconnect(true);
    delay(100);
    ESP.restart();
  }
}

bool wifiSetupDone() {
  return g_saved;
}

int wifiSetupSavedCount() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) return 0;
  int count = 0;
  if (prefs.getString(kKeySsid1, "").length() > 0) count++;
  if (prefs.getString(kKeySsid2, "").length() > 0) count++;
  prefs.end();
  return count;
}

bool wifiSetupHasSaved() {
  return wifiSetupSavedCount() > 0;
}

bool wifiSetupConnectSaved() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) return false;
  String ssid1 = prefs.getString(kKeySsid1, "");
  String pass1 = prefs.getString(kKeyPass1, "");
  String ssid2 = prefs.getString(kKeySsid2, "");
  String pass2 = prefs.getString(kKeyPass2, "");
  prefs.end();

  WiFiMulti multi;
  auto addNet = [&multi, &ssid1, &ssid2](const String &ssid,
                                         const String &pass) {
    if (ssid.length() == 0) return;
    if (ssid == ssid1 || ssid == ssid2) return;  // already added
    multi.addAP(ssid.c_str(), pass.c_str());
  };
  if (ssid1.length() > 0) multi.addAP(ssid1.c_str(), pass1.c_str());
  if (ssid2.length() > 0) multi.addAP(ssid2.c_str(), pass2.c_str());
  // Local config.h placeholders, if filled in and not already saved.
  addNet(String(WIFI_SSID_HOME), String(WIFI_PASS_HOME));
  addNet(String(WIFI_SSID_REXBURG), String(WIFI_PASS_REXBURG));

  if (ssid1.length() == 0 && ssid2.length() == 0 &&
      strlen(WIFI_SSID_HOME) == 0 && strlen(WIFI_SSID_REXBURG) == 0) {
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.disconnect(true);
  Serial.println("[wifi-setup] Connecting to saved network(s)...");
  uint32_t start = millis();
  while (millis() - start < kConnectTimeoutMs) {
    if (multi.run() == WL_CONNECTED) {
      Serial.print("[wifi-setup] Connected to ");
      Serial.print(WiFi.SSID());
      Serial.print(" @ ");
      Serial.println(WiFi.localIP());
      return true;
    }
    delay(500);
  }
  Serial.println("[wifi-setup] No saved network in range");
  return false;
}

}  // namespace eink
