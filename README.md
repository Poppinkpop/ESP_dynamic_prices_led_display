# \# ESP Dynamic Prices LED Display

# 

# A standalone ESP8266/ESP32 firmware that drives a red/green LED pair to

# nudge household electricity use toward cheap, dynamic-price quarter hours —

# without anyone needing to check an app or a graph.

# 

# Successor to an earlier Domoticz-dependent dzVents script; this project

# fetches day-ahead electricity prices directly from

# \[energy-charts.info](https://energy-charts.info) and calculates its own

# consumer price, so it no longer depends on a specific price sensor or

# Domoticz plugin to run.

# 

# \## What it does

# 

# \- Fetches quarter-hour EPEX day-ahead prices (currently NL bidding zone)

# &#x20; from energy-charts.info over HTTPS.

# \- Calculates a consumer price per quarter hour (EPEX + VAT + configurable

# &#x20; supply markup + configurable energy tax).

# \- Drives a red and a green LED across five price zones — from "blinking

# &#x20; green" (very cheap / negative price) to "blinking red" (most expensive

# &#x20; quarter hour of the day) — see the built-in \*\*Uitleg\*\* (Explanation) page

# &#x20; for the full rationale, including the ambient-persuasive-technology

# &#x20; research it's based on.

# \- Optional solar-export override via MQTT (reads a Domoticz P1 Smart Meter

# &#x20; message): forces green on when your panels are exporting enough power,

# &#x20; but only in the price zones where red would otherwise be lit.

# \- Publishes the current quarter-hour price/zone/export power to MQTT for

# &#x20; reuse elsewhere (e.g. in Domoticz).

# \- Built-in web interface at `esp-led.local` with four tabs: a day graph,

# &#x20; an explanation page, a settings page (all thresholds are configurable,

# &#x20; no reflashing needed), and a debug page with a live status overview and

# &#x20; a running log (see below).

# 

# \## Logging

# 

# The debug page (`/debug`) shows a normal, always-on log. If fetching

# today's prices fails repeatedly (2 consecutive failures, i.e. \~30 minutes

# without valid data), verbose logging turns on automatically and captures

# the HTTP status line, response headers, and heap snapshots around each

# fetch — enough detail to diagnose an upstream issue without having to log

# the full response body. Verbose logging can also be toggled manually from

# the same page.

# 

# \## Hardware

# 

# | | ESP8266 (NodeMCU) | ESP32 (untested on real hardware) |

# |---|---|---|

# | Red LED | D6 (GPIO12) | GPIO25 |

# | Green LED | D7 (GPIO13) | GPIO26 |

# 

# \## Getting started

# 

# 1\. Copy `include/secrets.h.example` to `include/secrets.h`.

# 2\. Open `include/secrets.h` and fill in your WiFi credentials using the

# &#x20;  macro names the firmware expects (`WIFI\_SSID`, `WIFI\_WACHTWOORD`) — see

# &#x20;  the comments in the example file for why the example itself

# &#x20;  deliberately uses different macro names.

# 3\. Build and flash with \[PlatformIO](https://platformio.org/) (see

# &#x20;  `platformio.ini` for the board environment).

# 4\. On first boot, check the serial monitor (115200 baud) for the WiFi scan

# &#x20;  and connection log, or visit `http://esp-led.local/debug` once it's on

# &#x20;  your network.

# 

# `secrets.h` is listed in `.gitignore` and is never committed.

# 

# \## Status

# 

# Working, tested project (ESP8266). The ESP32 pin mapping is defined but

# not yet validated on real hardware.

# 

# \## Future ideas

# 

# See \[ROADMAP.md](ROADMAP.md).

# 

# \## License

# 

# See \[LICENSE.txt](LICENSE.txt).

