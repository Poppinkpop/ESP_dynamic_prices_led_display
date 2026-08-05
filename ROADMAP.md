# Roadmap / future ideas

Ideas and possible future improvements for this project. Nothing here is
scheduled — this is a place to write things down before they're forgotten.

## Configurable EPEX bidding zone

Currently the bidding zone is hardcoded to `bzn=NL` when calling the
energy-charts.info price endpoint (see `haalPrijzenOp()` in `src/main.cpp`).
Make this configurable from the **Instellingen** (Settings) page — e.g. a
dropdown or text field for the bidding zone code — so the same firmware can
be used for other EPEX bidding zones (e.g. BE, DE-LU, FR, AT) without
recompiling. Would need to be stored in `config.json` alongside the other
settings, with `NL` as the default.

## ESP32 hardware validation

The ESP32 pin mapping (GPIO25/GPIO26) is defined in the code but has not
yet been tested on real ESP32 hardware — only on ESP8266. Validate on an
actual ESP32 board and adjust pins if needed.