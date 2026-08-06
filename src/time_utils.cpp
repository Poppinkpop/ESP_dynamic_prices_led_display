#include "time_utils.h"
#include "config.h"
#include "debug_log.h"

// ===================== TIME =====================
void timeSetup() {
  // Uses the configurable POSIX TZ string (default Europe/Amsterdam) so the
  // timezone can be changed via the Settings page without a firmware update.
  configTzTime(config.timezone, "pool.ntp.org", "time.nist.gov");
}

bool timeAvailable(struct tm &now) {
  time_t nowSec = time(nullptr);
  if (nowSec < 100000) return false;  // no NTP sync yet
  localtime_r(&nowSec, &now);

  static bool syncLogged = false;
  if (!syncLogged) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &now);
    Serial.print("NTP time synchronized: ");
    Serial.println(buf);
    debugLogAdd("NTP time synchronized: " + String(buf));
    syncLogged = true;
  }

  return true;
}

int quarterIndex(const struct tm &t) {
  int idx = t.tm_hour * 4 + (t.tm_min / 15);
  if (idx < 0) idx = 0;
  if (idx >= QUARTERS_PER_DAY) idx = QUARTERS_PER_DAY - 1;
  return idx;
}

String dateString(const struct tm &t) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  return String(buf);
}
