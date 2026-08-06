#include "debug_log.h"

// Capped at DEBUG_LOG_MAX / DEBUG_LOG_VERBOSE_MAX characters, oldest lines
// drop off — prevents unbounded memory growth on a device with only ~40KB
// free heap.
#define DEBUG_LOG_MAX 2000
#define DEBUG_LOG_VERBOSE_MAX 4000

String debugLog = "";
String debugLogVerbose = "";
bool   verboseLoggingActive = false;
int    consecutiveFailures = 0;
const int AUTO_VERBOSE_THRESHOLD = 2;  // after this many failed attempts, verbose logging turns on automatically

void debugLogAdd(const String& line) {
  debugLog += "[" + String(millis() / 1000) + "s] " + line + "\n";
  if (debugLog.length() > DEBUG_LOG_MAX) {
    // Trim the oldest lines, up to the next newline after the cut point, so
    // we never start mid-line.
    int cutPoint = debugLog.length() - DEBUG_LOG_MAX;
    int nextNewline = debugLog.indexOf('\n', cutPoint);
    if (nextNewline >= 0) {
      debugLog = "...(older lines trimmed)...\n" + debugLog.substring(nextNewline + 1);
    }
  }
}

void debugLogVerboseAdd(const String& line) {
  if (!verboseLoggingActive) return;  // silently do nothing while verbose logging is off
  debugLogVerbose += "[" + String(millis() / 1000) + "s] " + line + "\n";
  if (debugLogVerbose.length() > DEBUG_LOG_VERBOSE_MAX) {
    int cutPoint = debugLogVerbose.length() - DEBUG_LOG_VERBOSE_MAX;
    int nextNewline = debugLogVerbose.indexOf('\n', cutPoint);
    if (nextNewline >= 0) {
      debugLogVerbose = "...(older lines trimmed)...\n" + debugLogVerbose.substring(nextNewline + 1);
    }
  }
}
