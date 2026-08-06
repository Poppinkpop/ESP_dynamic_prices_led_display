# CLAUDE.md — esp-price-led / ESP_dynamic_prices_led_display

This file exists so a new Claude session (or Hein) can understand the whole
project in one read. Read this before touching any code.

## What this project does

ESP8266/ESP32 firmware that drives a red/green LED so household members can
tell — without an app or a chart — whether it's currently a good time to use
electricity on a dynamic energy contract (EPEX prices). Successor to the old
ESP_LED + Elektriciteitsprijs_LEDs dzVents scripts (Domoticz idx 400/401) —
no Domoticz dependency for prices or LED logic anymore. Background/philosophy
also lives in `PHILOSOPHY.md` and `README.md`; this file focuses on the code
architecture.

## ⚠️ Upgrading from the pre-internationalization version

Config field names changed from Dutch to English (e.g. `grens_laag` ->
`threshold_low`), and several files were renamed. On first boot after this
update, `config.json` on the device will NOT match the new field names, so
**all settings reset to their defaults**. Write down current settings before
flashing, or re-enter them via the Settings page afterwards. Delete the old
Dutch-named source files from the repo — they're superseded and unused:
`tijd.h/.cpp`, `prijzen.h/.cpp`, `led_logica.h/.cpp`, `wifi_verbinding.h/.cpp`.

## File structure

```
include/
  pinout.h            - GPIO pins (PIN_RED/PIN_GREEN) + HOSTNAME
  platform.h          - ESP8266 vs ESP32 includes, WebServerType typedef
  debug_log.h          \
  config.h               \
  time_utils.h              > declarations (extern globals + prototypes)
  prices.h                 /  — no implementation, headers only
  led_logic.h              /
  mqtt_module.h            /
  wifi_connection.h       /
  webinterface.h         /
  secrets.h           - WIFI_SSID/WIFI_WACHTWOORD, NOT in git (see .gitignore)
  secrets.h.example   - template
src/
  debug_log.cpp       - normal + verbose debug log (auto-escalation on failures)
  config.cpp          - LittleFS load/save of config.json
  time_utils.cpp      - NTP time, quarter index, date string (timezone now configurable)
  prices.cpp          - HTTPS fetch from energy-charts.info, DST gap-filling, bidding zone
  led_logic.cpp       - price -> zone -> LED status, solar feed-in override
  mqtt_module.cpp      - MQTT client, P1 message handling, HA/Domoticz discovery + publish
  wifi_connection.cpp - WiFi connect with diagnostics (scan, retries, RSSI logging)
  webinterface.cpp    - all 4 HTML pages + handlers + route registration (bilingual NL/EN)
  main.cpp            - only setup()/loop(), orchestrates the modules
backup/                - older main.cpp versions (v2, v3 monolith), no longer active
```

Every file is under ~400 lines (most under 130) — that was the point of the
Aug 2026 modularization: less to read/less tokens to work on one thing at a
time, and a clear place for everything to live.

## Module responsibilities and dependencies

Direction of `#include` (who uses whom — no circular includes between
headers, only .cpp files include headers of "neighbor" modules):

```
pinout.h, platform.h   <- no dependencies (base layer)
debug_log.h            <- no dependencies
config.h               <- no dependencies
time_utils.h           <- no dependencies (defines QUARTERS_PER_DAY);
                           time_utils.cpp reads config.timezone
prices.h                <- time_utils.h; prices.cpp reads config.bidding_zone
led_logic.h              <- no dependencies in the header itself;
                             led_logic.cpp uses pinout/config/time_utils/prices/mqtt_module
mqtt_module.h             <- platform.h;
                              mqtt_module.cpp uses pinout/config/time_utils/prices/led_logic/debug_log
wifi_connection.h          <- platform.h
webinterface.h             <- platform.h;
                               webinterface.cpp uses virtually every module (reads status from all of them)
main.cpp                    <- includes all headers, only setup()/loop()
```

Shared state goes through `extern` in headers — deliberately no separate
"globals" god-class, in keeping with this project's KIS philosophy.

Note the mutual relationship between `led_logic` and `mqtt_module`:
- `led_logic.cpp` reads `feedInWatt`/`p1DataReceived` (solar override)
- `mqtt_module.cpp` reads `fallbackMode` (no publish while in fallback)

This is not a circular *header* include (the .h files don't include each
other), only the .cpp files use each other's extern-declared symbols.

## Key design decisions (why, not just what)

- **WiFi hardcoded, no captive portal**: WiFiManager proved unreliable on
  this ESP8266 (same correct SSID/password failed via WiFiManager, worked
  flawlessly via plain `WiFi.begin()`). Hence credentials in
  `include/secrets.h` (gitignored).
- **Consumer price formula**: `(EPEX_ex_vat_ct × (1 + vat_percent/100)) +
  surcharge_ct + energy_tax_ct` — generic and configurable (was hardcoded to
  Dutch 1.21/2.0/11.085 values). Defaults still ship as Dutch 2025 rates,
  with a note on the Settings page telling NL users what they represent.
  See `consumerPriceCt()` in `led_logic.cpp`.
- **Five price zones** instead of raw numeric thresholds — configurable via
  the Settings page, see `determineZone()`. Zone names (`zoneName()`) are
  stable, machine-readable English identifiers (`zone_low`, `zone_high`, ...)
  used as MQTT state values — deliberately NOT translated per UI language,
  so dashboards don't break when someone switches the web UI language.
- **EPEX bidding zone configurable**: `config.bidding_zone` (default `NL`)
  is passed as the `bzn` parameter to energy-charts.info, which supports all
  EPEX zones through the same API shape. Scope is EPEX-only — non-EPEX
  markets (UK, Nord Pool, US) are out of scope, would need a different API
  integration entirely.
- **Timezone configurable**: `config.timezone` is a POSIX TZ string (default
  `CET-1CEST,M3.5.0,M10.5.0/3`, Europe/Amsterdam), applied via
  `configTzTime()` in `timeSetup()`. Re-applied immediately on Settings save,
  no restart needed.
- **UI language configurable (NL/EN)**: `config.ui_language`. Implemented as
  a tiny inline `t(dutch, english)` helper in `webinterface.cpp`, not a
  separate string-table/i18n library — deliberately simple for a project
  with a handful of pages. The EPEX bidding-zone chooser on the Settings page
  is only shown when the UI language is English; the underlying setting is
  still one unified config (switching to English and back doesn't lose or
  lock a previously-set non-NL zone).
- **Currency stays euro-only**: no multi-currency support planned.
- **Solar feed-in override (P1 via MQTT)**: reads the existing Domoticz MQTT
  output topic, filters on `idx==1`/`svalue6` itself. Deliberately NO
  hysteresis — every cycle is freshly recalculated, to avoid a class of bugs
  seen in the old dzVents setup (feed-in well above the threshold, but the
  green LED stayed off due to a stuck intermediate state). Left out of the
  MQTT Discovery sensors on purpose (Aug 2026): not every system can supply
  this value to the ESP app, so it stays P1/MQTT-input-only, not published.
- **DST**: energy-charts.info already delivers quarter-hour granularity; on
  the transition day, `fillGaps()` simply fills missing quarters with the
  last known value. Deliberately no separate DST logic.
- **HTTPS with `setInsecure()`**: no certificate validation, a deliberate
  pragmatic choice for this read-only, public, non-sensitive source. On
  ESP8266, BearSSL buffers are shrunk (1KB/1KB instead of the default
  ~16KB) to avoid connect failures under memory pressure.
- **Two-tier logging**: normal (always on) + verbose (HTTP status/headers/
  heap, auto-activates after 2 consecutive failed fetch attempts, or
  manually). Reason: energy-charts.info occasionally returns a valid but
  empty/incomplete JSON response; without verbose logging there was no way
  to see what went wrong.
- **Fallback behavior**: no WiFi/time/price data → both LEDs blink.
- **Home Assistant / Domoticz MQTT Discovery** (Aug 2026): publishes two
  retained discovery-config messages (`homeassistant/sensor/esp_led_price/
  config` and `.../esp_led_price_zone/config`) plus plain retained state
  topics (`esp_led/price/state`, `esp_led/price/zone`). Domoticz's own MQTT
  Client Gateway has supported HA-style discovery natively since Domoticz
  2022.1 (enable "Auto Discovery", default prefix `homeassistant`, in its
  hardware settings) — so the same messages make the sensors appear
  automatically in both systems, no separate integration code per platform.
  Deliberately no `device_class: monetary` on the price sensor: that device
  class expects an ISO 4217 currency code as the unit, and `ct/kWh` isn't
  one — using it anyway would cause Home Assistant statistics warnings. This
  replaces the old single JSON blob on `esp_led/prijs`, which no longer
  exists — if any external script still parses that topic, it needs to move
  to the new price/zone topics.

## Known, already-fixed bugs (don't reintroduce)

1. The fetch-retry timer used to get stamped even when the very first
   attempt was skipped because NTP hadn't synced yet → caused a needless
   15-minute wait. Fixed: `lastFetchAttempt` is only updated in
   `main.cpp`/`loop()` when `timeAvailable()` is true.
2. BearSSL's default large TLS buffers (~16KB) caused silent `connect()`
   failures under memory pressure. Fixed with `setBufferSizes(1024,1024)`.

## Hardware pins

- ESP8266: red=D6/GPIO12, green=D7/GPIO13 (same as the old ESP_LED)
- ESP32: red=GPIO25, green=GPIO26 (not yet tested on real hardware)

## Web interface (4 tabs, in `webinterface.cpp`)

- **Chart** (`/`, default once everything is ready): canvas day chart.
  Caption: "Display per quarter-hour. Colors follow your settings. Black
  outline marks the current quarter-hour." (bilingual, see `t()` calls)
- **About** (`/about`): condensed — LED meaning, configurable zones, solar
  override, hardware wiring, links to README.md/PHILOSOPHY.md on GitHub.
  The scientific-background section (Ham & Midden 2010; Weiser & Brown 1995)
  was deliberately removed from this tab (Aug 2026) — it still lives in
  PHILOSOPHY.md, linked from here.
- **Settings** (`/settings`): language, price zone thresholds (with a color
  legend/swatches explaining which zone maps to which chart/LED color),
  price breakdown, solar override, region (EPEX zone — English UI only —
  and timezone), MQTT.
- **Debug** (`/debug`, default until everything is ready): live status,
  startup log, restart button.

`allSystemsReady()` (static in `webinterface.cpp`) decides whether `/` shows
the chart or the debug page: time + MQTT + P1 data must all be OK.

## Build & workflow

- **Environment**: Visual Studio Code + PlatformIO, project at
  `~/upload/ESP_dynamic_prices_led_display/` (RPi4, user hein)
- **Repo**: github.com/Poppinkpop/ESP_dynamic_prices_led_display (private)
- **Secrets**: copy `include/secrets.h.example` to `include/secrets.h` and
  fill in `WIFI_SSID`/`WIFI_WACHTWOORD` — never commit this file (already
  in `.gitignore`). Note: this file's own field name (`WIFI_WACHTWOORD`)
  was left as-is rather than renamed, since Claude doesn't have its content
  and it's a personal, gitignored file — rename it yourself if you want full
  consistency, and update the reference in `main.cpp` to match.
- **Backups**: old monolithic versions live in `backup/` (v2, v3) —
  historical, not maintained.

## Internationalization status (Aug 2026)

Step-by-step plan, each step logged in Hein's memory notes so a new session
can resume without re-explaining:

1. ✅ English translation of all code/comments/identifiers/docs (this update)
2. ✅ Configurable EPEX bidding zone (`config.bidding_zone`)
3. ✅ Configurable timezone (`config.timezone`)
4. ✅ Generic price breakdown (VAT%/surcharge/energy tax, Dutch defaults + note)
5. ✅ Configurable UI language (NL/EN), EPEX zone chooser shown in English only
6. ✅ Home Assistant/Domoticz MQTT Discovery for price + zone

All six were delivered together in this update, per an explicit decision to
batch them (see memory notes) rather than ship step by step. Currency stays
euro-only; non-EPEX markets stay out of scope — both were explicit decisions,
not oversights.

## Working agreements for Claude on this project

- Always ask before assuming, especially for architecture choices.
- KIS over clever/complex constructions; industry-standard over custom.
- New shared state: `extern` in the header of the module that "owns" that
  state, not a separate globals header.
- Change a module primarily through its own `.h`/`.cpp` pair; if another
  module needs something new, extend the extern list in the owner's header
  rather than moving the state to the consumer.
