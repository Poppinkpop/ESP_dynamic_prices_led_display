/*
====================================================================
  esp-price-led — quarter-hour price LED indicator
  Version: v4 (v3 + internationalization: English codebase, configurable
  EPEX bidding zone, configurable timezone, NL/EN UI, generic price
  breakdown, Home Assistant/Domoticz MQTT Discovery)
====================================================================
  This file only contains setup()/loop() and orchestrates the modules.
  For the full project explanation (goal, WiFi choice, P1 override,
  consumer price formula, DST approach, HTTPS choice, logging approach,
  internationalization decisions) see CLAUDE.md in the project root.
====================================================================
*/

#include <Arduino.h>
#include <LittleFS.h>
#include "secrets.h"   // WIFI_SSID / WIFI_WACHTWOORD — local file, not in git (see .gitignore)
#include "platform.h"
#include "pinout.h"
#include "debug_log.h"
#include "config.h"
#include "time_utils.h"
#include "prices.h"
#include "led_logic.h"
#include "mqtt_module.h"
#include "wifi_connection.h"
#include "webinterface.h"

void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.println("esp-price-led v4 — start");

  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_GREEN, OUTPUT);
  digitalWrite(PIN_RED, LOW);
  digitalWrite(PIN_GREEN, LOW);

  if (!LittleFS.begin()) {
    Serial.println("LittleFS mount failed — formatting...");
    LittleFS.format();
    LittleFS.begin();
  }
  configLoad();

  pricesLoad();  // last received prices from flash; empty (NAN) if there are none

  // ---- WiFi: hardcoded credentials, like the old, always-working ESP_LED
  // sketch. Deliberate choice after extensive testing: WiFiManager's
  // captive-portal provisioning proved unreliable on this ESP8266 (see
  // CLAUDE.md); a simple WiFi.begin() worked flawlessly every time. The
  // credentials themselves are NOT here, but in include/secrets.h (see
  // WIFI_SSID/WIFI_WACHTWOORD there) — that file is in .gitignore and is
  // therefore never committed to GitHub. On a fresh checkout, copy
  // secrets.h.example to secrets.h and fill in your own values.

  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);  // prevents packet loss/connect failures from modem sleep
  WiFi.persistent(false);               // no flash wear, always a fresh WiFi.begin()
  WiFi.hostname(HOSTNAME);
  delay(100);  // gives the radio a moment after the mode switch, known ESP8266 recommendation

  if (!connectWifi(WIFI_SSID, WIFI_WACHTWOORD)) {
    Serial.println("WiFi connect failed after multiple attempts — restarting in 10s");
    delay(10000);
    ESP.restart();
  }
  Serial.print("WiFi connected, IP: ");
  Serial.println(WiFi.localIP());
  debugLogAdd("WiFi connected, IP=" + WiFi.localIP().toString());

// ---- mDNS: esp-led-XXXXXX.local ----
  // Same collision as the MQTT client ID (see mqtt_module.cpp): HOSTNAME
  // alone is identical across boards running this same firmware, so two
  // boards would fight over the same "esp-led.local" mDNS record. Suffixed
  // with the last 3 bytes of the MAC address for a unique, per-board
  // hostname with no manual per-board configuration needed.
  String macSuffix = WiFi.macAddress();
  macSuffix.replace(":", "");
  String mdnsHostname = String(HOSTNAME) + "-" + macSuffix.substring(6);  // e.g. esp-led-AABBCC
  if (MDNS.begin(mdnsHostname.c_str())) {
    Serial.println("mDNS active: " + mdnsHostname + ".local");
    MDNS.addService("http", "tcp", 80);
    debugLogAdd("mDNS active: " + mdnsHostname + ".local");
  } else {
    Serial.println("mDNS start failed (not critical)");
    debugLogAdd("mDNS start failed (not critical)");
  }

  timeSetup();
  debugLogAdd("NTP sync started (configTzTime called, timezone=" + String(config.timezone) + ")");

  mqttClient.setCallback(mqttMessageReceived);

  webinterfaceRegisterRoutes();
}

void loop() {
  webServer.handleClient();
#ifdef ESP8266
  MDNS.update();  // only needed on ESP8266; ESP32's ESPmDNS is event-based
#endif
  mqttConnect();
  mqttClient.loop();

  struct tm rolloverTime;
  if (timeAvailable(rolloverTime)) pricesRollover(rolloverTime);

  if (millis() - lastFetchAttempt > FETCH_INTERVAL_MS || lastFetchAttempt == 0) {
    struct tm timeCheck;
    if (timeAvailable(timeCheck)) {
      lastFetchAttempt = millis();
      updatePrices();
    }
    // Otherwise: time not synchronized yet — do NOT reset the timer, so the
    // next loop cycle (~50ms later) retries immediately instead of waiting
    // 15 minutes.
  }

  updateLeds();
  mqttPublishIfNeeded();

  delay(50);
}
