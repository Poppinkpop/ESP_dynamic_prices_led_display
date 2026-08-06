#include "wifi_connection.h"
#include <Arduino.h>

// ===================== WIFI (with verbose diagnostics) =====================

const char* wifiStatusText(wl_status_t status) {
  switch (status) {
    case WL_IDLE_STATUS:     return "IDLE (not started yet)";
    case WL_NO_SSID_AVAIL:   return "SSID NOT FOUND";
    case WL_SCAN_COMPLETED:  return "SCAN COMPLETE";
    case WL_CONNECTED:       return "CONNECTED";
    case WL_CONNECT_FAILED:  return "CONNECT FAILED (wrong password or AP refusing?)";
    case WL_CONNECTION_LOST: return "CONNECTION LOST";
    case WL_DISCONNECTED:    return "DISCONNECTED";
    default:                 return "UNKNOWN STATUS";
  }
}

// Connects with verbose logging, accounting for a few known ESP8266
// quirks encountered during this project:
//  - setSleepMode(WIFI_NONE_SLEEP) / persistent(false): already set in main.cpp.
//  - Lower transmit power (setOutputPower): on marginal power supplies (cheap
//    USB cable/adapter) the current spike during transmit can cause a brief
//    brownout, making connecting unreliable in a board-dependent way — a
//    known ESP8266 issue.
//  - WiFi.scanNetworks() beforehand: shows whether the target network is even
//    visible and at what signal strength, instead of guessing blindly.
//  - Bounded attempts with status code + RSSI per step, instead of an endless
//    silent "......" that gives no diagnostic information at all.
bool connectWifi(const char* ssid, const char* password) {
  Serial.println("--- WiFi scan (checks whether the target network is visible) ---");
  int found = WiFi.scanNetworks();
  bool networkVisible = false;
  for (int i = 0; i < found; i++) {
    Serial.printf("  '%s'  RSSI=%d dBm  channel=%d%s\n",
                  WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i),
                  WiFi.SSID(i) == ssid ? "   <-- target network" : "");
    if (WiFi.SSID(i) == ssid) networkVisible = true;
  }
  if (!networkVisible) {
    Serial.println("WARNING: target network not seen in the scan! (can still work "
                    "if the router uses a hidden SSID, but that's the first suspect)");
  }

  WiFi.disconnect(true);
  delay(100);
  WiFi.setOutputPower(17.0);  // slightly below the ESP8266 maximum (~20.5 dBm) — reduces
                                // the current spike during transmit, against brownouts on
                                // marginal power supplies. Can go lower (e.g. 15.0) if this
                                // isn't enough.

  const int MAX_ATTEMPTS = 5;
  for (int attempt = 1; attempt <= MAX_ATTEMPTS; attempt++) {
    Serial.printf("Connect attempt %d/%d...\n", attempt, MAX_ATTEMPTS);
    WiFi.begin(ssid, password);

    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
      delay(500);
      Serial.printf("  status=%s (code %d), RSSI=%d dBm, free heap=%u bytes\n",
                     wifiStatusText(WiFi.status()), (int)WiFi.status(),
                     WiFi.RSSI(), (unsigned)ESP.getFreeHeap());
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.println("Connected!");
      return true;
    }

    Serial.println("  Attempt failed — short pause and retry...");
    WiFi.disconnect(true);
    delay(2000);
  }
  return false;
}
