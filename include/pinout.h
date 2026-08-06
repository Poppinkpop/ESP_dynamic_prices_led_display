#pragma once

// ===================== PINS =====================
#ifdef ESP8266
  #define PIN_RED   12   // D6 in NodeMCU numbering — same as the old ESP_LED project
  #define PIN_GREEN 13   // D7 in NodeMCU numbering
#else
  // ESP32: not yet tested on real hardware — TODO validate/adjust once an
  // actual ESP32 board with this wiring exists.
  #define PIN_RED   25
  #define PIN_GREEN 26
#endif

#define HOSTNAME "esp-led"   // -> reachable as esp-led.local
