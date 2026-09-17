#pragma once
#include <Arduino.h>

// ===================== CONFIG (persistent, LittleFS) =====================
//
// NOTE ON UPGRADING FROM THE OLD DUTCH-FIELD-NAME VERSION:
// Field names changed from Dutch to English (e.g. grens_laag -> threshold_low).
// An existing config.json written by the old firmware will NOT match these
// keys, so all settings reset to the defaults below on first boot after
// upgrading. Write down your current settings before flashing, or re-enter
// them via the Settings page afterwards.
struct Config {
  char  mqtt_broker[40]    = "192.168.2.110";
  uint16_t mqtt_port       = 1883;
  char  mqtt_topic_p1[64]  = "RPI4/out";  // Domoticz/Home Assistant MQTT output; we filter on idx==1 ourselves

  // ---- Internationalization ----
  char  bidding_zone[8]    = "NL";   // EPEX bidding zone code (NL, DE, FR, BE, AT, ...) — see prices.cpp
  char  timezone[64]       = "CET-1CEST,M3.5.0,M10.5.0/3";  // POSIX TZ string, default Europe/Amsterdam
  char  ui_language[3]     = "nl";   // "nl" or "en" — controls Settings page fields and page text

  // ---- Price zone thresholds (ct/kWh, consumer price) ----
  float threshold_negative = 14.0f;   // below this: zone_negative
  float threshold_low      = 23.0f;   // up to this: zone_low
  float threshold_mid      = 30.0f;   // up to this: zone_mid
  float threshold_high     = 45.0f;   // up to this: zone_high; above: zone_very_high

  float solar_feedin_threshold_watt = 1250.0f;  // from this feed-in power upward: green minimum "on" (no hysteresis)

  // ---- Chart: cheapest contiguous block ----
  uint8_t cheapest_hours_count = 3;  // length (hours) of the cheapest contiguous block highlighted in the chart; 0 = off

  // ---- Generic price breakdown (was Dutch-tax-specific; now generic with a
  // Dutch-default note shown in the Settings page for NL users) ----
  float vat_percent   = 21.0f;    // VAT/BTW percentage applied to the raw exchange price
  float surcharge_ct  = 2.0f;     // supplier surcharge/margin, VAT included — adjust per country/contract
  float energy_tax_ct = 11.085f;  // energy tax, VAT included — Dutch default (2025 rate); adjust per country
};

extern Config config;

void configLoad();
void configSave();
