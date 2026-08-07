#pragma once
#include <Arduino.h>
#include "time_utils.h"  // QUARTERS_PER_DAY

// NAN = no valid value at that position.
extern float pricesToday[QUARTERS_PER_DAY];
extern float pricesTomorrow[QUARTERS_PER_DAY];
extern bool  tomorrowAvailable;
extern String currentDate;   // "YYYY-MM-DD" of pricesToday

extern unsigned long lastFetchAttempt;
extern const unsigned long FETCH_INTERVAL_MS;

// Fills 'target' (array of QUARTERS_PER_DAY floats, pre-set to NAN) with
// quarter-hour prices (EUR/kWh) for the given day and the configured
// bidding zone (config.bidding_zone). Returns true on success.
bool fetchPrices(const String &date, float *target);

// Fills missing quarters (NAN) with the last known value before them.
void fillGaps(float *target);

// Fetches today/tomorrow, including the midnight rollover and the
// auto-escalation of verbose logging on repeated failures. Called
// periodically from loop() (see FETCH_INTERVAL_MS).
void updatePrices();

// Forces an immediate re-fetch of today's (and tomorrow's, if it was already
// available) prices, bypassing the normal 15-minute fetch interval. Called
// after a Settings save, so the chart reflects a changed bidding zone or
// timezone without needing a manual restart.
void forceRefetchPrices();
