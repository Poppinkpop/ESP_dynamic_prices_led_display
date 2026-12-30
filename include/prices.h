#pragma once
#include <Arduino.h>
#include "time_utils.h"  // QUARTERS_PER_DAY

// NAN = no valid value at that position.
extern float pricesToday[QUARTERS_PER_DAY];
extern float pricesTomorrow[QUARTERS_PER_DAY];
extern bool  tomorrowAvailable;
extern String currentDate;   // "YYYY-MM-DD" of pricesToday; older than today = last received prices, kept because fetching failed
extern time_t lastFetchSuccess;  // moment of the last successful fetch, 0 = never

extern unsigned long lastFetchAttempt;
extern const unsigned long FETCH_INTERVAL_MS;

// Fills 'target' (array of QUARTERS_PER_DAY floats, pre-set to NAN) with
// quarter-hour prices (EUR/kWh) for the given day and the configured
// bidding zone (config.bidding_zone). Source: energy-charts.info; if that fails
// Enever (only for zone NL and with ENEVER_TOKEN in secrets.h). True on success.
bool fetchPrices(const String &date, float *target);

// Fills missing quarters (NAN) with the last known value before them.
void fillGaps(float *target);

// True if pricesToday really holds the prices of the given day.
bool pricesAreForToday(const struct tm &now);

// Loads the last received prices from flash (LittleFS). Called once in setup().
void pricesLoad();

// Midnight rollover: 'tomorrow' becomes 'today' once that day has started.
// Without 'tomorrow' data the old prices stay. Called every loop() cycle.
void pricesRollover(const struct tm &now);

// Fetches today/tomorrow if missing, including the
// auto-escalation of verbose logging on repeated failures. Called
// periodically from loop() (see FETCH_INTERVAL_MS).
void updatePrices();

// Makes loop() fetch missing prices right away instead of after the normal
// 15-minute interval. Called after a Settings save. clearOld = true (bidding
// zone or timezone changed) also discards the stored prices, because they no
// longer match the settings; otherwise they are kept.
void forceRefetchPrices(bool clearOld);
