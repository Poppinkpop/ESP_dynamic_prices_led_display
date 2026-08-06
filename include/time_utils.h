#pragma once
#include <Arduino.h>
#include <time.h>

// Quarter-hour prices: index = hour*4 + (minute/15), 0..99 (room for DST day length).
#define QUARTERS_PER_DAY 100

// Applies config.timezone (POSIX TZ string) via configTzTime(). Call again if
// the timezone setting changes at runtime (e.g. after saving Settings).
void timeSetup();

bool timeAvailable(struct tm &now);
int quarterIndex(const struct tm &t);
String dateString(const struct tm &t);
