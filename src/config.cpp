#include "config.h"
#include <LittleFS.h>
#include <ArduinoJson.h>

Config config;
static const char* CONFIG_PATH = "/config.json";

void configLoad() {
  if (!LittleFS.exists(CONFIG_PATH)) {
    Serial.println("No config.json found — using defaults");
    return;
  }
  File f = LittleFS.open(CONFIG_PATH, "r");
  if (!f) {
    Serial.println("Could not open config.json — using defaults");
    return;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.print("config.json parse error: ");
    Serial.println(err.c_str());
    return;
  }
  strlcpy(config.mqtt_broker, doc["mqtt_broker"] | config.mqtt_broker, sizeof(config.mqtt_broker));
  config.mqtt_port = doc["mqtt_port"] | config.mqtt_port;
  strlcpy(config.mqtt_topic_p1, doc["mqtt_topic_p1"] | config.mqtt_topic_p1, sizeof(config.mqtt_topic_p1));

  strlcpy(config.bidding_zone, doc["bidding_zone"] | config.bidding_zone, sizeof(config.bidding_zone));
  strlcpy(config.timezone, doc["timezone"] | config.timezone, sizeof(config.timezone));
  strlcpy(config.ui_language, doc["ui_language"] | config.ui_language, sizeof(config.ui_language));

  config.threshold_negative = doc["threshold_negative"] | config.threshold_negative;
  config.threshold_low      = doc["threshold_low"]      | config.threshold_low;
  config.threshold_mid      = doc["threshold_mid"]      | config.threshold_mid;
  config.threshold_high     = doc["threshold_high"]     | config.threshold_high;
  config.solar_feedin_threshold_watt = doc["solar_feedin_threshold_watt"] | config.solar_feedin_threshold_watt;
  config.cheapest_hours_count = doc["cheapest_hours_count"] | config.cheapest_hours_count;

  config.vat_percent   = doc["vat_percent"]   | config.vat_percent;
  config.surcharge_ct  = doc["surcharge_ct"]  | config.surcharge_ct;
  config.energy_tax_ct = doc["energy_tax_ct"] | config.energy_tax_ct;
  Serial.println("config.json loaded");
}

void configSave() {
  JsonDocument doc;
  doc["mqtt_broker"]    = config.mqtt_broker;
  doc["mqtt_port"]      = config.mqtt_port;
  doc["mqtt_topic_p1"]  = config.mqtt_topic_p1;

  doc["bidding_zone"]  = config.bidding_zone;
  doc["timezone"]      = config.timezone;
  doc["ui_language"]   = config.ui_language;

  doc["threshold_negative"] = config.threshold_negative;
  doc["threshold_low"]      = config.threshold_low;
  doc["threshold_mid"]      = config.threshold_mid;
  doc["threshold_high"]     = config.threshold_high;
  doc["solar_feedin_threshold_watt"] = config.solar_feedin_threshold_watt;
  doc["cheapest_hours_count"] = config.cheapest_hours_count;

  doc["vat_percent"]   = config.vat_percent;
  doc["surcharge_ct"]  = config.surcharge_ct;
  doc["energy_tax_ct"] = config.energy_tax_ct;

  File f = LittleFS.open(CONFIG_PATH, "w");
  if (!f) {
    Serial.println("Could not write config.json!");
    return;
  }
  serializeJson(doc, f);
  f.close();
  Serial.println("config.json saved");
}
