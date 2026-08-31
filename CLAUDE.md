# CLAUDE.md — esp-price-led / ESP_dynamic_prices_led_display

Read this before touching any code. Background/philosophy lives in
`PHILOSOPHY.md`/`README.md`; this file is architecture only.

## What it does

ESP8266/ESP32 firmware driving a red/green LED so household members can
tell, without an app or chart, whether it's currently a good time to use
electricity on a dynamic (EPEX) energy contract. Replaces the old
ESP_LED + dzVents/Domoticz setup — no Domoticz dependency for prices or
LED logic.

## File structure
include/.h - declarations only (extern globals + prototypes)
src/.cpp - implementation, one .cpp per .h of the same name
main.cpp - only setup()/loop(), orchestrates the modules
backup/ - old monolithic main.cpp versions, not maintained
secrets.h - WIFI_SSID/WIFI_WACHTWOORD, gitignored; copy from secrets.h.example


Modules: `debug_log`, `config`, `time_utils`, `prices`, `led_logic`,
`mqtt_module`, `wifi_connection`, `webinterface`. Each under ~400 lines.
Include direction: base layer (`pinout`/`platform`/`debug_log`/`config`) →
`time_utils` → `prices`/`led_logic` → `mqtt_module`/`wifi_connection` →
`webinterface` → `main`. No circular header includes; only `.cpp` files
reach into a neighbor module's `extern` symbols. Shared state = `extern`
in the header of the module that owns it, never a separate globals file.

`led_logic.cpp` reads `feedInWatt`/`p1DataReceived` (mqtt_module) for the
solar override; `mqtt_module.cpp` reads `fallbackMode` (led_logic) to skip
publishing while in fallback. Not a header cycle, just cross-`.cpp` reads.

## Key design decisions

- **WiFi hardcoded**, no captive portal: WiFiManager was unreliable on
  this ESP8266; plain `WiFi.begin()` always worked. Credentials in
  `secrets.h` only.
- **Consumer price** = `(EPEX_ex_vat_ct × (1+vat%/100)) + surcharge_ct +
  energy_tax_ct`, all configurable; Dutch 2025 defaults. Standing charge
  and tax rebate out of scope.
- **Five price zones** (configurable thresholds) drive both LED and chart
  color. `zoneName()` values are stable English identifiers, not
  translated — so MQTT dashboards don't break on a UI language switch.
- **Blink interval** 1500ms (`BLINK_INTERVAL_MS` in `led_logic.cpp`),
  shared by both blinking zones (`zone_negative` green blink and
  `zone_very_high` red blink). Was 2000ms; changed because 2s was too
  slow to register at a glance.
- **EPEX bidding zone** (`config.bidding_zone`) passed as `bzn` to
  energy-charts.info. EPEX-only scope; non-EPEX markets (UK/Nord
  Pool/US) would need a different API. Zone dropdown shown in **both**
  NL and EN Settings UI — one shared field, no per-language duplication.
- **Timezone** (`config.timezone`, POSIX TZ string) shown as a named-region
  dropdown with a "Custom" fallback for manual entry; re-applied via
  `timeSetup()` immediately on save, no restart.
- **Settings SAVE always** calls `forceRefetchPrices()` (clears
  today/tomorrow, resets `lastFetchAttempt`) so the chart reflects a
  changed zone/timezone immediately, and disconnects MQTT to force a
  clean reconnect with any new broker settings.
- **UI language** (`config.ui_language`): tiny inline `t(nl,en)` helper,
  not a string-table library — deliberately simple for a handful of
  pages. Language `<select>` auto-submits on change.
- **Currency euro-only**, no multi-currency support planned.
- **Solar feed-in override**: reads Domoticz MQTT P1 output, filters
  `idx==1`/`svalue6` itself. No hysteresis (avoids a stuck-state bug seen
  in the old dzVents setup). Only overrides red→green, never touches
  green. Not published as its own Discovery sensor (not every system can
  supply it).
- **DST**: `fillGaps()` forward-fills missing quarters (covers both the
  transition day and stray API gaps). No separate DST logic.
- **HTTPS `setInsecure()`**: deliberate for this read-only, public,
  non-sensitive source. ESP8266 BearSSL buffers shrunk to 1KB/1KB
  (default ~16KB caused `connect()` failures under memory pressure).
- **Two-tier logging**: normal always on; verbose (HTTP status/headers/
  heap) auto-activates after 2 consecutive failed fetches, or manually.
- **Fallback**: no WiFi/time/price data → both LEDs blink.
- **HA/Domoticz MQTT Discovery**: retained config topics
  `homeassistant/sensor/esp_led_price(_zone)/config` + state topics
  `esp_led/price/state` and `esp_led/price/zone`. Domoticz's MQTT Client
  Gateway supports HA-style discovery natively since 2022.1 ("Auto
  Discovery", prefix `homeassistant`) — same messages surface in both
  systems. No `device_class: monetary` (unit `ct/kWh` isn't ISO 4217).
  Settings page shows a read-only list of these published topics.
  Replaced the old single JSON blob on `esp_led/prijs`.
- **Multi-board safety**: MQTT client ID and mDNS hostname are both
  suffixed with the last 3 bytes of `WiFi.macAddress()` (e.g.
  `esp-led-AABBCC`). Without this, two boards running this firmware
  fight over the same client ID — the broker kicks one session every
  time the other (re)connects, causing a reconnect loop and an
  intermittently-wrong "MQTT NIET VERBONDEN" status. `WiFi.hostname()`
  (called before `WiFi.begin()`, before MAC is reliable) is deliberately
  left unsuffixed — not the cause of the bug, low priority.

## Known, already-fixed bugs (don't reintroduce)

1. Fetch-retry timer used to get stamped even when the first attempt was
   skipped (NTP not synced) → spurious 15-min wait. Fixed: only stamped
   in `main.cpp`/`loop()` when `timeAvailable()` is true.
2. BearSSL's default ~16KB TLS buffers caused silent `connect()`
   failures under memory pressure. Fixed with `setBufferSizes(1024,1024)`.
3. MQTT client ID / mDNS hostname collision across multiple boards
   running this firmware. Fixed with the MAC-suffix (see above).

## Hardware pins

ESP8266: red=D6/GPIO12, green=D7/GPIO13. ESP32: red=GPIO25, green=GPIO26
(untested on real hardware).

## Web interface (`webinterface.cpp`, 4 tabs, bilingual)

- **Chart** (`/`, default once ready): date/day/time header, then the
  top chart — labeled "Consumentenprijs (incl. btw)", min/max/current
  price. Bars are two stacked segments per quarter: bottom = raw EPEX
  incl. VAT (~95% opacity), top = surcharge+tax (~35%), split fraction
  computed per bar from its own epexCt/consumerCt ratio (an earlier
  day-relative-opacity version was tried and rejected). Below it, a
  second, smaller chart (120px vs 200px) labeled "EPEX-prijs (excl.
  btw)": zone-colored bars of the raw EPEX price ex-VAT per quarter,
  its own min/max/current caption, and a visible zero line so negative
  prices extend below the axis (raw EPEX dips negative more often than
  the consumer price, which surcharge+tax usually push positive). The
  Chart page auto-refreshes every 30s via a JS `setTimeout(location.
  reload())` — scoped to this page only, so Settings/Debug don't reload
  mid-edit.
- **About** (`/about`): condensed LED/zone/solar/hardware explainer +
  links to README/PHILOSOPHY on GitHub.
- **Settings** (`/settings`): language; price zone thresholds with color
  swatches; price breakdown; solar override; region (bidding zone +
  timezone, both shown regardless of UI language); MQTT broker/port/
  P1-topic plus a read-only "what the ESP publishes" block.
- **Debug** (`/debug`, default until ready): live status, startup log,
  restart button. `allSystemsReady()` (time+MQTT+P1 all OK) decides
  whether `/` shows Chart or Debug.

## Build & workflow

- VS Code + PlatformIO, project at `~/upload/ESP_dynamic_prices_led_display/`
  (RPi4, user hein).
- Repo: github.com/Poppinkpop/ESP_dynamic_prices_led_display (private).
- Secrets: copy `secrets.h.example` → `secrets.h`, fill in
  `WIFI_SSID`/`WIFI_WACHTWOORD`. Never commit (`.gitignore`).
- Old monolithic versions: `backup/` (v2, v3), historical only.

## Working agreements for Claude on this project

- Always ask before assuming, especially for architecture choices.
- KIS over clever/complex; industry-standard over custom.
- New shared state → `extern` in the owning module's header, not a
  globals file.
- Change a module primarily through its own `.h`/`.cpp` pair.