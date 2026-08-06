#pragma once
#include "platform.h"

// Human-readable text for a WiFi status code — saves guessing in the Serial Monitor.
const char* wifiStatusText(wl_status_t status);

// Connects with verbose logging (pre-scan, multiple attempts with status
// code+RSSI per step, lower transmit power against brownouts). See CLAUDE.md
// for the full rationale. Deliberately hardcoded credentials instead of a
// WiFiManager captive portal — see secrets.h.example.
bool connectWifi(const char* ssid, const char* password);
