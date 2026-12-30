# ESP Dynamic Prices LED Display

A standalone ESP8266/ESP32 firmware that drives a red/green LED pair to
nudge household electricity use toward cheap, dynamic-price quarter hours —
without anyone needing to check an app or a graph.

Successor to an earlier Domoticz-dependent dzVents script; this project
fetches day-ahead electricity prices directly from
[energy-charts.info](https://energy-charts.info) and calculates its own
consumer price, so it no longer depends on a specific price sensor or
Domoticz plugin to run.

## What it does

- Fetches quarter-hour EPEX day-ahead prices from energy-charts.info over
  HTTPS, for a **configurable EPEX bidding zone** (default `NL`; any EPEX
  zone energy-charts.info supports can be entered).
- Falls back to [Enever](https://enever.nl) when energy-charts.info fails
  (zone `NL` only, needs a free token as `ENEVER_TOKEN` in `secrets.h`).
- Calculates a consumer price per quarter hour: raw exchange price + a
  configurable VAT percentage + a configurable supplier surcharge + a
  configurable energy tax. Defaults ship as Dutch 2025 rates, with a note
  on the Settings page for Dutch users on what they represent — adjust
  them to match your own contract/country.
- Drives a red and a green LED across five price zones — from "blinking
  green" (very cheap / negative price) to "blinking red" (most expensive
  quarter hour of the day) — see the built-in **About** page for the full
  rationale.
- Optional solar-export override via MQTT (reads a Domoticz P1 Smart Meter
  message): forces green on when your panels are exporting enough power,
  but only in the price zones where red would otherwise be lit.
- Publishes price and price-zone to MQTT using **Home Assistant MQTT
  Discovery**, so both Home Assistant and Domoticz (2022.1+, with Auto
  Discovery enabled) pick up the sensors automatically — see
  [MQTT output](#mqtt-output) below.
- Built-in web interface at `esp-led.local`, bilingual (Dutch/English, no
  reflash needed to switch), with four tabs: a day chart, an about/help
  page, a settings page (all thresholds, region and language are
  configurable), and a debug page with a live status overview and a
  running log.

## Web interface

| Tab | Path | What's there |
| --- | --- | --- |
| Chart | `/` (default once ready) | Two stacked day charts: consumer price incl. VAT (each bar split into raw exchange price, bottom/intense, and surcharge + energy tax on top, subtle) and raw EPEX price excl. VAT (with a visible zero line, since it dips negative more often). Both colored by price zone. The cheapest contiguous block of hours (length configurable in Settings) is highlighted in green on both charts; the current quarter is outlined in black. Hover or tap either chart for that quarter-hour's exact price — shown on both charts at once. Date/time header, hour axis every 3h, today's low/high/current price, auto-refreshes every 30s. |
| About | `/about` | How the LEDs and price zones work, the solar-export override, the cheapest-block chart highlight, hardware wiring, and links to [PHILOSOPHY.md](PHILOSOPHY.md) for the full background. |
| Settings | `/settings` | Language (NL/EN), price zone thresholds (with a color legend), price breakdown, solar-export threshold, cheapest-hours chart highlight length, region (EPEX bidding zone — shown in the English UI — and timezone), MQTT broker settings. |
| Debug | `/debug` (default until ready) | Live status (WiFi/NTP/MQTT/P1), free heap, uptime, a running startup log, an on-demand verbose log, and a restart button. |

## MQTT output

On every fresh MQTT connection, the ESP publishes (retained) the Home
Assistant/Domoticz discovery config for two sensors, then publishes their
state every quarter hour.

**1. Discovery config — price** (retained, once per connection)
Topic: `homeassistant/sensor/esp_led_price/config`
```json
{
  "name": "Electricity Price",
  "unique_id": "esp_led_price",
  "object_id": "esp_led_price",
  "state_topic": "esp_led/price/state",
  "unit_of_measurement": "ct/kWh",
  "icon": "mdi:currency-eur",
  "state_class": "measurement",
  "device": {
    "identifiers": ["esp_led_display"],
    "name": "ESP LED Price Display",
    "manufacturer": "Poppinkpop",
    "model": "esp-price-led"
  }
}
```

**2. Discovery config — price zone** (retained, once per connection)
Topic: `homeassistant/sensor/esp_led_price_zone/config`
```json
{
  "name": "Electricity Price Zone",
  "unique_id": "esp_led_price_zone",
  "object_id": "esp_led_price_zone",
  "state_topic": "esp_led/price/zone",
  "icon": "mdi:palette",
  "device": {
    "identifiers": ["esp_led_display"],
    "name": "ESP LED Price Display",
    "manufacturer": "Poppinkpop",
    "model": "esp-price-led"
  }
}
```

**3. State — price** (retained, every quarter hour)
Topic: `esp_led/price/state` — plain payload, no JSON: `23.45`

**4. State — price zone** (retained, every quarter hour)
Topic: `esp_led/price/zone` — plain payload, one of:
`zone_negative`, `zone_low`, `zone_mid`, `zone_high`, `zone_very_high`

Home Assistant picks these up automatically via its MQTT integration.
For Domoticz, enable **Auto Discovery** on your MQTT Client Gateway
(Setup → Hardware; default prefix `homeassistant`) — supported natively
since Domoticz 2022.1. Both then show one device, "ESP LED Price Display",
with a Price and a Price Zone sensor.

Note: solar-export power (P1) is read by the ESP for the LED override, but
is deliberately **not** published as its own sensor — not every household
setup can supply that value to the ESP in the first place.

## Logging

The debug page (`/debug`) shows a normal, always-on log. If fetching
today's prices fails repeatedly (2 consecutive failures, i.e. ~30 minutes
without valid data), verbose logging turns on automatically and captures
the HTTP status line, response headers, and heap snapshots around each
fetch — enough detail to diagnose an upstream issue without having to log
the full response body. Verbose logging can also be toggled manually from
the same page.

## Hardware

|           | ESP8266 (NodeMCU) | ESP32 (untested on real hardware) |
| --------- | ------------------ | --------------------------------- |
| Red LED   | D6 (GPIO12)         | GPIO25                            |
| Green LED | D7 (GPIO13)         | GPIO26                            |

## Getting started

1. Copy `include/secrets.h.example` to `include/secrets.h`.
2. Open `include/secrets.h` and fill in your WiFi credentials using the
   macro names the firmware expects (`WIFI_SSID`, `WIFI_WACHTWOORD`) — see
   the comments in the example file for why the example itself
   deliberately uses different macro names.
3. Build and flash with [PlatformIO](https://platformio.org/) (see
   `platformio.ini` for the board environment).
4. On first boot, check the serial monitor (115200 baud) for the WiFi scan
   and connection log, or visit `http://esp-led.local/debug` once it's on
   your network.
5. Open `http://esp-led.local/settings` to set your language, price zone
   thresholds, price breakdown (VAT/surcharge/energy tax), EPEX bidding
   zone (switch the UI to English to see the zone chooser), timezone, and
   MQTT broker.

`secrets.h` is listed in `.gitignore` and is never committed.

> **Upgrading from a pre-internationalization build?** Config field names
> changed from Dutch to English, so `config.json` on the device won't match
> and all settings reset to their defaults on first boot after flashing.
> Note down your current settings first, or re-enter them via Settings
> afterwards.

## Status

Working, tested project (ESP8266). The ESP32 pin mapping is defined but
not yet validated on real hardware. EPEX bidding zones only — other
markets (e.g. UK, Nord Pool, US) are out of scope. Euro-only, no
multi-currency support.

## Why this project?

This repository contains not only the technical implementation, but also
the design philosophy behind it.

➡️ **[Read the Project Philosophy](PHILOSOPHY.md)**

It explains why this project uses simple red/green LEDs instead of
presenting only graphs and numbers, and how a little behavioural
psychology can help an entire household make smarter energy decisions.

## Future ideas

See [ROADMAP.md](ROADMAP.md).

## License

See [LICENSE.txt](LICENSE.txt).