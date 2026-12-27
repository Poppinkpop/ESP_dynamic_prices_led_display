#include "led_logic.h"
#include "pinout.h"
#include "config.h"
#include "time_utils.h"
#include "prices.h"
#include "mqtt_module.h"  // feedInWatt, p1DataReceived (solar override)

bool redOn = false, greenOn = false;
bool redBlink = false, greenBlink = false;
static unsigned long lastBlinkToggle = 0;
static const unsigned long BLINK_INTERVAL_MS = 1000;  // was 1500; a bit faster (27-12-2026)
static bool blinkState = false;

bool fallbackMode = false;

// Consumer price (ct/kWh) from the raw, VAT-excluded EPEX day-ahead price
// (EUR/kWh) fetched from energy-charts.info. Formula:
//   consumerPrice = (EPEX_ex_vat * (1 + config.vat_percent/100))  <- exchange price + VAT
//                    + config.surcharge_ct                        <- supplier surcharge/margin, VAT included
//                    + config.energy_tax_ct                       <- energy tax, VAT included
// Deliberately NOT included (scope choice): a fixed monthly standing charge
// and any government energy-tax rebate — that would make this unnecessarily
// complex for the goal of this project (a simple, directly usable price
// signal). All defaults ship with a Dutch value, editable per country/
// contract on the Settings page — see the note there for NL users.
// All thresholds (config.threshold_*) and everything shown/published are in
// consumer-price terms — never the raw exchange price directly.
float consumerPriceCt(float epexExVatEurKwh) {
  float epexExVatCt = epexExVatEurKwh * 100.0f;
  return (epexExVatCt * (1.0f + config.vat_percent / 100.0f)) + config.surcharge_ct + config.energy_tax_ct;
}

Zone determineZone(float epexExVatEurKwh) {
  float ct = consumerPriceCt(epexExVatEurKwh);
  if (ct < config.threshold_negative) return ZONE_NEGATIVE;
  if (ct <= config.threshold_low)     return ZONE_LOW;
  if (ct <= config.threshold_mid)     return ZONE_MID;
  if (ct <= config.threshold_high)    return ZONE_HIGH;
  return ZONE_VERY_HIGH;
}

const char* zoneName(Zone z) {
  switch (z) {
    case ZONE_NEGATIVE:  return "zone_negative";
    case ZONE_LOW:       return "zone_low";
    case ZONE_MID:       return "zone_mid";
    case ZONE_HIGH:      return "zone_high";
    case ZONE_VERY_HIGH: return "zone_very_high";
    default:             return "unknown";
  }
}

const char* zoneColor(Zone z) {
  switch (z) {
    case ZONE_NEGATIVE:  return "#00c853";  // extra bright green — "blinking", best possible signal
    case ZONE_LOW:       return "#66bb6a";  // green
    case ZONE_MID:       return "#ffb300";  // orange — red+green
    case ZONE_HIGH:      return "#e53935";  // red
    case ZONE_VERY_HIGH: return "#8e0000";  // dark red — "blinking"
    default:              return "#999999";
  }
}

void updateLeds() {
  struct tm now;
  bool noTime = !timeAvailable(now);

  float currentPrice = NAN;
  if (!noTime) {
    currentPrice = pricesToday[quarterIndex(now)];
  }

  // pricesToday may hold an older day's prices (kept for the Chart page when
  // fetching fails). Those must never drive the zone colors or MQTT.
  fallbackMode = noTime || isnan(currentPrice) || !pricesAreForToday(now);

  if (fallbackMode) {
    // No time, or no prices for today: both LEDs blink (agreed fallback behavior)
    redBlink = true;
    greenBlink = true;
    redOn = false;
    greenOn = false;
  } else {
    Zone z = determineZone(currentPrice);
    switch (z) {
      case ZONE_NEGATIVE:
        greenBlink = true;  greenOn = false;
        redBlink = false;   redOn = false;
        break;
      case ZONE_LOW:
        greenBlink = false; greenOn = true;
        redBlink = false;   redOn = false;
        break;
      case ZONE_MID:
        greenBlink = false; greenOn = true;
        redBlink = false;   redOn = true;
        break;
      case ZONE_HIGH:
        greenBlink = false; greenOn = false;
        redBlink = false;   redOn = true;
        break;
      case ZONE_VERY_HIGH:
        greenBlink = false; greenOn = false;
        redBlink = true;    redOn = false;
        break;
      default:
        break;
    }

    // Solar feed-in override: green minimum "on", but ONLY in the zones where
    // red would otherwise be lit (zone_mid/high/very_high) — not in zone_low
    // (green is already on there) and not in zone_negative (green already
    // blinks there, and "blinking" is the best signal, so there's nothing to
    // override). No hysteresis: every cycle this is freshly recalculated from
    // feedInWatt, so there's no intermediate state that can "get stuck" like
    // in the old dzVents setup.
    bool overridePossibleInThisZone = (z == ZONE_MID || z == ZONE_HIGH || z == ZONE_VERY_HIGH);
    if (p1DataReceived && feedInWatt >= config.solar_feedin_threshold_watt && overridePossibleInThisZone) {
      greenOn = true;
    }
  }

  if (millis() - lastBlinkToggle > BLINK_INTERVAL_MS) {
    lastBlinkToggle = millis();
    blinkState = !blinkState;
  }

  digitalWrite(PIN_RED,   redBlink   ? blinkState : redOn);
  digitalWrite(PIN_GREEN, greenBlink ? blinkState : greenOn);
}
