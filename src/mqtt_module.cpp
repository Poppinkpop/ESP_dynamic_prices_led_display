#include "mqtt_module.h"
#include "pinout.h"
#include "config.h"
#include "time_utils.h"
#include "prices.h"
#include "led_logic.h"
#include "debug_log.h"
#include <ArduinoJson.h>

// ===================== MQTT =====================
//
// Publishes two Home Assistant-style MQTT Discovery sensors: price and zone.
// Domoticz's own MQTT Client Gateway has supported HA-style discovery
// natively since Domoticz 2022.1 (enable "Auto Discovery" in its hardware
// settings, default prefix "homeassistant") — so the exact same messages
// make the sensors appear in both Home Assistant and Domoticz, no separate
// integration code needed for either. See CLAUDE.md for the full design
// notes. This replaces the old single JSON blob on esp_led/prijs.

static const char* DISCOVERY_PRICE_CONFIG_TOPIC = "homeassistant/sensor/esp_led_price/config";
static const char* DISCOVERY_ZONE_CONFIG_TOPIC  = "homeassistant/sensor/esp_led_price_zone/config";
static const char* PRICE_STATE_TOPIC = "esp_led/price/state";
static const char* ZONE_STATE_TOPIC  = "esp_led/price/zone";

WiFiClient   mqttNetClient;
PubSubClient mqttClient(mqttNetClient);

float feedInWatt = 0.0f;
bool  p1DataReceived = false;

static bool discoveryPublished = false;  // reset to false on every fresh connect, see mqttConnect()

// Receives messages on ALL subscribed topics (currently only mqtt_topic_p1,
// i.e. RPI4/out). Domoticz publishes every device message there — we filter
// strictly on idx==1 (P1 Smart Meter) ourselves and read svalue6 (feed-in
// power in Watts) from it.
void mqttMessageReceived(char* topic, byte* payload, unsigned int length) {
  JsonDocument filter;
  filter["idx"] = true;
  filter["svalue6"] = true;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload, length, DeserializationOption::Filter(filter));
  if (err) return;

  int idx = doc["idx"] | -1;
  if (idx != 1) return;  // only the P1 Smart Meter, ignore all other RPI4/out messages

  // svalue6 arrives as a JSON string (e.g. "1290"); ArduinoJson parses this
  // correctly into a number via .as<float>().
  if (doc["svalue6"].isNull()) return;
  feedInWatt = doc["svalue6"].as<float>();
  if (!p1DataReceived) {
    debugLogAdd("First P1 message received, feed-in=" + String(feedInWatt, 0) + "W");
  }
  p1DataReceived = true;
}

// Publishes the retained HA/Domoticz discovery config for both sensors.
// Called once per fresh MQTT connection (see discoveryPublished) rather than
// on every loop — the config itself rarely changes, and retained messages
// mean clients pick it up even if published just once.
static void mqttPublishDiscovery() {
  JsonDocument device;
  device["identifiers"][0] = "esp_led_display";
  device["name"] = "ESP LED Price Display";
  device["manufacturer"] = "Poppinkpop";
  device["model"] = "esp-price-led";

  JsonDocument priceDoc;
  priceDoc["name"] = "Electricity Price";
  priceDoc["unique_id"] = "esp_led_price";
  priceDoc["object_id"] = "esp_led_price";
  priceDoc["state_topic"] = PRICE_STATE_TOPIC;
  priceDoc["unit_of_measurement"] = "ct/kWh";
  priceDoc["icon"] = "mdi:currency-eur";
  priceDoc["state_class"] = "measurement";
  priceDoc["device"] = device;
  String pricePayload;
  serializeJson(priceDoc, pricePayload);
  mqttClient.publish(DISCOVERY_PRICE_CONFIG_TOPIC, pricePayload.c_str(), true);  // retained

  JsonDocument zoneDoc;
  zoneDoc["name"] = "Electricity Price Zone";
  zoneDoc["unique_id"] = "esp_led_price_zone";
  zoneDoc["object_id"] = "esp_led_price_zone";
  zoneDoc["state_topic"] = ZONE_STATE_TOPIC;
  zoneDoc["icon"] = "mdi:palette";
  zoneDoc["device"] = device;
  String zonePayload;
  serializeJson(zoneDoc, zonePayload);
  mqttClient.publish(DISCOVERY_ZONE_CONFIG_TOPIC, zonePayload.c_str(), true);  // retained

  Serial.println("MQTT discovery config published (price + zone)");
  debugLogAdd("MQTT discovery config published (price + zone)");
}

void mqttPublishIfNeeded() {
  static int lastPublishedQuarter = -1;
  static String lastPublishedDate = "";

  struct tm now;
  if (!timeAvailable(now) || fallbackMode) return;

  if (mqttClient.connected() && !discoveryPublished) {
    mqttPublishDiscovery();
    discoveryPublished = true;
  }

  int idx = quarterIndex(now);
  String today = dateString(now);
  if (idx == lastPublishedQuarter && today == lastPublishedDate) {
    return;  // already published for this quarter-hour, avoid spamming
  }

  float epexPrice = pricesToday[idx];
  if (isnan(epexPrice)) return;

  float priceCt = consumerPriceCt(epexPrice);
  Zone z = determineZone(epexPrice);

  if (mqttClient.connected()) {
    mqttClient.publish(PRICE_STATE_TOPIC, String(priceCt, 2).c_str(), true);   // retained
    mqttClient.publish(ZONE_STATE_TOPIC, zoneName(z), true);                    // retained
    Serial.printf("MQTT published: price=%.2f ct/kWh, zone=%s\n", priceCt, zoneName(z));
    lastPublishedQuarter = idx;
    lastPublishedDate = today;
  }
}

void mqttConnect() {
  if (mqttClient.connected()) return;
  static unsigned long lastAttempt = 0;
  if (millis() - lastAttempt < 5000) return;  // non-blocking, try at most every 5s
  lastAttempt = millis();

  mqttClient.setServer(config.mqtt_broker, config.mqtt_port);
  Serial.print("MQTT connecting to ");
  Serial.print(config.mqtt_broker);
  Serial.print(":");
  Serial.print(config.mqtt_port);
  Serial.print(" ... ");
// Client ID must be unique per device — HOSTNAME alone collides when
  // multiple boards run this same firmware (the broker only allows one
  // active session per client ID; a second board with the same ID kicks
  // the first one off, causing a reconnect loop on both). Suffixed with
  // the last 3 bytes of the MAC address, which is unique per board and
  // needs no per-board manual configuration.
  static String mqttClientId = "";
  if (mqttClientId.length() == 0) {
    String mac = WiFi.macAddress();
    mac.replace(":", "");
    mqttClientId = String(HOSTNAME) + "-" + mac.substring(6);  // e.g. esp-led-AABBCC
  }
  // No username/password (agreed choice)
  if (mqttClient.connect(mqttClientId.c_str())) {
    Serial.println("OK");
    mqttClient.subscribe(config.mqtt_topic_p1);
    Serial.print("Subscribed to: ");
    Serial.println(config.mqtt_topic_p1);
    debugLogAdd("MQTT connected to " + String(config.mqtt_broker) + ":" + String(config.mqtt_port) +
                 ", subscribed to " + String(config.mqtt_topic_p1));
    discoveryPublished = false;  // fresh connection: re-publish discovery config once
  } else {
    Serial.print("failed, state=");
    Serial.println(mqttClient.state());
    debugLogAdd("MQTT connect failed, state=" + String(mqttClient.state()));
  }
}
