#pragma once
#include <Arduino.h>

// ===================== LED LOGIC =====================

enum Zone { ZONE_NEGATIVE, ZONE_LOW, ZONE_MID, ZONE_HIGH, ZONE_VERY_HIGH, ZONE_UNKNOWN };

// LED status (same pattern as the old ESP_LED)
extern bool redOn, greenOn;
extern bool redBlink, greenBlink;

// Fallback: no WiFi / no valid price data -> both LEDs blink.
// Also read by mqtt_module (no MQTT publish while in fallback).
extern bool fallbackMode;

// Consumer price (ct/kWh) from the raw, VAT-excluded EPEX day-ahead price
// (EUR/kWh). See CLAUDE.md for the full formula explanation.
float consumerPriceCt(float epexExVatEurKwh);

Zone determineZone(float epexExVatEurKwh);

// Machine-readable zone identifier (stable across UI languages — used as the
// MQTT state value, so dashboards don't break when the UI language changes).
const char* zoneName(Zone z);

// Color per zone, used for both the status card and the chart.
const char* zoneColor(Zone z);

void updateLeds();
