#pragma once
#include <Arduino.h>

// ===================== DEBUG LOG (for the Debug page) =====================
// Two log levels, both visible on the Debug page:
//   - Normal log (debugLog): always active, concise.
//   - Verbose log (debugLogVerbose): HTTP status line, response headers and a
//     heap snapshot right before JSON parsing. Only filled when
//     verboseLoggingActive is true.
// Verbose logging turns ON: manually via a button on the Debug page, or
// automatically after AUTO_VERBOSE_THRESHOLD consecutive failed price fetch
// attempts (see prices.cpp). Once auto-activated it stays ON until manually
// turned off. Not persisted across a restart (deliberately simple). Full
// background: see CLAUDE.md.

extern String debugLog;
extern String debugLogVerbose;
extern bool   verboseLoggingActive;
extern int    consecutiveFailures;
extern const int AUTO_VERBOSE_THRESHOLD;

void debugLogAdd(const String& line);
void debugLogVerboseAdd(const String& line);
