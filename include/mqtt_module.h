#pragma once
#include <Arduino.h>
#include <PubSubClient.h>
#include "platform.h"

extern WiFiClient   mqttNetClient;
extern PubSubClient mqttClient;

// P1/solar feed-in — updated via MQTT (RPI4/out, idx==1, svalue6 = feed-in
// power in Watts). NO hysteresis (deliberate choice) — see CLAUDE.md for the
// full rationale.
extern float feedInWatt;
extern bool  p1DataReceived;

// Receives messages on all subscribed topics (currently only mqtt_topic_p1).
void mqttMessageReceived(char* topic, byte* payload, unsigned int length);

void mqttConnect();

// Publishes the price + zone state (and, once per fresh connection, the
// Home Assistant MQTT Discovery config for both) if there's something new to
// report for the current quarter-hour.
void mqttPublishIfNeeded();
