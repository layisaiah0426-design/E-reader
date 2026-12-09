#pragma once
//
// wifi_setup.h — Hotspot WiFi setup web page (first-time setup on phone).
//
// Behaviour: when the device has no saved WiFi (or none is in range),
// the main sketch enters setup mode and calls wifiSetupBegin(). The
// device starts an open WiFi access point named SETUP_AP_SSID
// ("EINK-SETUP", see config.h) and serves a setup page on port 80.
// The user joins the AP on their phone, opens the page, picks a nearby
// network (or types an SSID), enters the password, and saves. A second
// network (Rexburg apartment) can be saved on the same page. On save
// the credentials are stored in Preferences (namespace "eink-wifi",
// keys ssid1/pass1/ssid2/pass2), the AP is stopped, and the device
// restarts (ESP.restart()) so it can connect to the saved network(s).
//
// Captive portal: YES, DNS is included. A DNSServer (part of the
// ESP32 Arduino core, <DNSServer.h>) answers every DNS query with the
// AP address, and any unknown HTTP path redirects to "/" — so phones
// pop the setup page automatically. If DNSServer ever becomes
// unavailable, delete the dnsServer member / calls in wifi_setup.cpp
// and the HTTP redirect alone still serves the page to anyone who
// opens the AP address directly.
//
// Security note: the setup AP is OPEN (no password) and the WiFi
// password is sent in plain HTTP on the device's own AP. That is the
// standard ESP32 first-time-setup pattern: the AP exists only during
// setup and is stopped as soon as credentials are saved. The password
// is stored ONLY in Preferences (NVS, namespace "eink-wifi") — never
// in a file, never in a log, never sent anywhere else. Do not add
// logging of password values.
//
// Scanning: WiFi.scanNetworks() is slow, so the scan runs once at AP
// start and the list is cached; it is re-run only when the user taps
// the Rescan link (GET /rescan).
//
// API for the main sketch (all in namespace eink):
//   wifiSetupBegin()        — start AP + web server (setup mode).
//   wifiSetupLoop()         — call from loop() while in setup mode;
//                             handles web clients + captive DNS and
//                             restarts ~2 s after a successful save so
//                             the confirmation page is delivered first.
//   wifiSetupDone()         — true once credentials were saved and the
//                             device is about to restart.
//   wifiSetupSavedCount()   — 0, 1 or 2 saved networks.
//   wifiSetupHasSaved()     — true if at least one SSID is saved.
//   wifiSetupConnectSaved() — try the saved network(s) via WiFiMulti;
//                             true if connected. Call this BEFORE
//                             deciding to enter setup mode.
//
// The main sketch owns the e-ink screen; this module only draws the
// one "Setup mode — join EINK-SETUP on your phone" notice via Ui::
// at AP start. Everything else here is the web server.
//

#include <Arduino.h>

namespace eink {

// Start the setup AP + web server. Safe to call once per boot; a
// second call while setup is already running is a no-op.
void wifiSetupBegin();

// Handle web clients (and captive-portal DNS) while in setup mode.
// Must be called repeatedly from loop() while in setup mode.
void wifiSetupLoop();

// True once credentials were saved and the device is about to restart.
bool wifiSetupDone();

// Number of saved networks (0, 1 or 2).
int wifiSetupSavedCount();

// True if at least one SSID is saved in Preferences.
bool wifiSetupHasSaved();

// Try the saved network(s) via WiFiMulti. Returns true if connected.
// Also tries the config.h placeholders (WIFI_SSID_HOME /
// WIFI_SSID_REXBURG) if they are filled in locally and differ from
// the saved ones. Blocks up to ~15 s while connecting.
bool wifiSetupConnectSaved();

}  // namespace eink
