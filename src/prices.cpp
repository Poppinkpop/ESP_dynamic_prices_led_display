#include "prices.h"
#include "platform.h"
#include "config.h"
#include "debug_log.h"
#include <ArduinoJson.h>

// ===================== FETCHING PRICES (energy-charts.info) =====================
// energy-charts.info covers all EPEX bidding zones through the same API shape
// (just a different `bzn` query parameter), which is why we only support EPEX
// zones for now — see CLAUDE.md for the full scope decision.

float pricesToday[QUARTERS_PER_DAY];
float pricesTomorrow[QUARTERS_PER_DAY];
bool  tomorrowAvailable = false;
String currentDate = "";

unsigned long lastFetchAttempt = 0;
const unsigned long FETCH_INTERVAL_MS = 15UL * 60UL * 1000UL;  // try every 15 min

bool fetchPrices(const String &date, float *target) {
  debugLogAdd("Fetching prices for " + date + " (zone " + String(config.bidding_zone) + ") ...");
#ifdef ESP8266
  std::unique_ptr<BearSSL::WiFiClientSecure> client(new BearSSL::WiFiClientSecure);
#else
  std::unique_ptr<WiFiClientSecure> client(new WiFiClientSecure);
#endif
  client->setInsecure();  // deliberate choice, see CLAUDE.md / README
#ifdef ESP8266
  // Known ESP8266/BearSSL memory fix: by default BearSSL reserves ~16KB per
  // direction for TLS buffers, which under memory pressure (WebServer + MQTT
  // + JSON already active) can cause connect() to fail before we even talk to
  // the server. Smaller buffers use far less RAM.
  //
  // BUT: the receive buffer must hold one complete TLS record. 1KB only works
  // if the server agrees to send records of max 1KB (Max Fragment Length
  // Negotiation, MFLN). Since Oct 2026 energy-charts.info does not: it sends
  // the headers in a small record and the whole JSON body (1.9-3.6KB) in one
  // record, so with 1KB the headers arrived ("200 OK") but the body could not
  // be decrypted -> "JSON parse error: EmptyInput". So: probe MFLN first; if the
  // server supports it keep 1KB/1KB, otherwise 6KB receive / 512B send — room
  // for the current responses (max ~3.8KB on a DST day) and still far below
  // BearSSL's ~17KB default that caused the connect() failures.
  bool mfln = BearSSL::WiFiClientSecure::probeMaxFragmentLength("api.energy-charts.info", 443, 1024);
  if (mfln) {
    client->setBufferSizes(1024, 1024);
  } else {
    client->setBufferSizes(6144, 512);
  }
  debugLogVerboseAdd(String("TLS buffers: ") + (mfln ? "1KB/1KB (server supports MFLN)" : "6KB/512B (server has no MFLN)"));
#endif

  // day+1 as 'end' — the API then returns exactly that one day
  time_t t = 0;
  struct tm dateTm = {};
  strptime(date.c_str(), "%Y-%m-%d", &dateTm);
  t = mktime(&dateTm);
  t += 24 * 3600;
  struct tm nextDateTm;
  localtime_r(&t, &nextDateTm);
  String endDate = dateString(nextDateTm);

  String url = "https://api.energy-charts.info/price?bzn=" + String(config.bidding_zone) +
               "&start=" + date + "&end=" + endDate;

  Serial.print("Fetching: ");
  Serial.println(url);
  //debugLogAdd("Free heap before connect: " + String((unsigned)ESP.getFreeHeap()) + " bytes");
  debugLogAdd("Free heap before connect: " + String((unsigned)ESP.getFreeHeap()) + 
            " bytes, largest block: " + String((unsigned)ESP.getMaxFreeBlockSize()) + " bytes");
  WiFiClient *netClient = client.get();
  if (!netClient->connect("api.energy-charts.info", 443)) {
    Serial.println("Connecting to energy-charts.info failed");
#ifdef ESP8266
    char sslError[128];
    client->getLastSSLError(sslError, sizeof(sslError));
    Serial.print("BearSSL error detail: ");
    Serial.println(sslError);
    debugLogAdd("ERROR: connect failed (" + date + "), BearSSL detail: " + String(sslError));
#else
    debugLogAdd("ERROR: connecting to energy-charts.info failed (" + date + ")");
#endif
    return false;
  }

  // Simple manual HTTPS GET (no HTTPClient dependency, KIS)
  netClient->print(String("GET /price?bzn=") + config.bidding_zone + "&start=" + date + "&end=" + endDate +
                    " HTTP/1.1\r\n" +
                    "Host: api.energy-charts.info\r\n" +
                    "Connection: close\r\n\r\n");

  unsigned long timeoutStart = millis();
  while (netClient->connected() && !netClient->available()) {
    if (millis() - timeoutStart > 10000) {
      Serial.println("Timeout waiting for response");
      debugLogAdd("ERROR: timeout waiting for energy-charts.info response (" + date + ")");
      return false;
    }
    delay(10);
  }

  // Read headers until the blank line. In verbose-logging mode we log every
  // header line (including the status line) — exactly the info needed to
  // tell a 429/500/empty-body response apart from a normal 200 OK that
  // happens to carry empty price data.
  bool firstLine = true;
  while (netClient->connected()) {
    String line = netClient->readStringUntil('\n');
    if (firstLine) {
      debugLogVerboseAdd("HTTP status line: " + line);
      firstLine = false;
    } else if (line != "\r" && line.length() > 0) {
      debugLogVerboseAdd("Header: " + line);
    }
    if (line == "\r") break;
  }
  //debugLogVerboseAdd("Free heap after headers, before JSON parse: " + String((unsigned)ESP.getFreeHeap()) + " bytes");
  debugLogAdd("Free heap before connect: " + String((unsigned)ESP.getFreeHeap()) + 
            " bytes, largest block: " + String((unsigned)ESP.getMaxFreeBlockSize()) + " bytes");
  // JSON filter: only parse unix_seconds and price, saves a lot of memory
  JsonDocument filter;
  filter["unix_seconds"] = true;
  filter["price"] = true;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, *netClient, DeserializationOption::Filter(filter));
  netClient->stop();

  if (err) {
    Serial.print("Price JSON parse error: ");
    Serial.println(err.c_str());
    debugLogAdd("ERROR: JSON parse error (" + date + "): " + String(err.c_str()));
    return false;
  }

  JsonArray ts = doc["unix_seconds"];
  JsonArray pr = doc["price"];
  if (ts.isNull() || pr.isNull() || ts.size() == 0 || ts.size() != pr.size()) {
    Serial.println("No usable price data in response");
    debugLogAdd("ERROR: no usable price data in response (" + date + ")");
    debugLogVerboseAdd("Empty/invalid price data: ts.size()=" + String(ts.size()) + ", pr.size()=" + String(pr.size()));
    return false;
  }

  int filledCount = 0;
  for (size_t i = 0; i < ts.size(); i++) {
    time_t sec = ts[i].as<time_t>();
    float priceMwh = pr[i].as<float>();
    struct tm itemTm;
    localtime_r(&sec, &itemTm);
    if (dateString(itemTm) != date) continue;  // edge point outside the requested day
    int idx = quarterIndex(itemTm);
    target[idx] = priceMwh / 1000.0f;  // EUR/MWh -> EUR/kWh
    filledCount++;
  }

  Serial.printf("Prices %s: %d quarter-hour points received\n", date.c_str(), filledCount);
  debugLogAdd("Prices " + date + ": " + String(filledCount) + " quarter-hour points received");

  if (filledCount > 0) fillGaps(target);

  return filledCount > 0;
}

// Fills missing quarters (NAN) with the last known value before them. Covers
// both the DST transition (92 instead of 96 quarters -> the "extra" hour when
// switching back to winter time doesn't exist in the source data) and any
// stray gaps in the API response. Deliberately simple choice: one inaccurate
// hour is less costly than extra complexity for one day a year.
void fillGaps(float *target) {
  float lastValue = NAN;
  for (int i = 0; i < QUARTERS_PER_DAY; i++) {
    if (!isnan(target[i])) {
      lastValue = target[i];
    } else if (!isnan(lastValue)) {
      target[i] = lastValue;
    }
    // Stays NAN if there hasn't been any value yet (start of the day) — that
    // resolves itself once the first real value comes in.
  }
}

void updatePrices() {
  struct tm now;
  if (!timeAvailable(now)) {
    Serial.println("Time not synchronized yet — price fetch deferred");
    return;
  }

  String today = dateString(now);

  // New day: clear pricesToday, or shift pricesTomorrow into pricesToday
  if (currentDate != today) {
    if (tomorrowAvailable) {
      memcpy(pricesToday, pricesTomorrow, sizeof(pricesToday));
      Serial.println("Midnight rollover: 'tomorrow' data becomes 'today'");
      debugLogAdd("Midnight rollover to " + today + ": 'tomorrow' data becomes 'today'");
    } else {
      for (int i = 0; i < QUARTERS_PER_DAY; i++) pricesToday[i] = NAN;
      debugLogAdd("Midnight rollover to " + today + ": no 'tomorrow' data ready, fetching fresh");
    }
    for (int i = 0; i < QUARTERS_PER_DAY; i++) pricesTomorrow[i] = NAN;
    tomorrowAvailable = false;
    currentDate = today;
  }

  // Today not (fully) available yet? Try to fetch it.
  // Track success/failure: repeated failure auto-escalates verbose logging
  // (see AUTO_VERBOSE_THRESHOLD), and recovery gets a clear line in the
  // normal log.
  bool todayEmpty = isnan(pricesToday[quarterIndex(now)]);
  if (todayEmpty) {
    bool success = fetchPrices(today, pricesToday);
    if (success) {
      if (consecutiveFailures > 0) {
        debugLogAdd("Data fetch recovered after " + String(consecutiveFailures) + " failed attempt(s)");
      }
      consecutiveFailures = 0;
    } else {
      consecutiveFailures++;
      if (consecutiveFailures == AUTO_VERBOSE_THRESHOLD && !verboseLoggingActive) {
        verboseLoggingActive = true;
        debugLogAdd("Verbose logging auto-activated after " + String(consecutiveFailures) +
                     " failed attempts (" + String(consecutiveFailures * 15) + " min without valid data)");
      }
    }
  }

  // Fetch tomorrow starting at 13:20 (same time as the previous Python
  // service), so there's no gap at midnight.
  if (!tomorrowAvailable && (now.tm_hour > 13 || (now.tm_hour == 13 && now.tm_min >= 20))) {
    time_t t = mktime(&now) + 24 * 3600;
    struct tm tomorrowTm;
    localtime_r(&t, &tomorrowTm);
    String tomorrowStr = dateString(tomorrowTm);
    if (fetchPrices(tomorrowStr, pricesTomorrow)) {
      tomorrowAvailable = true;
    }
  }
}

void forceRefetchPrices() {
  debugLogAdd("Forcing immediate price re-fetch after Settings save");
  for (int i = 0; i < QUARTERS_PER_DAY; i++) pricesToday[i] = NAN;
  for (int i = 0; i < QUARTERS_PER_DAY; i++) pricesTomorrow[i] = NAN;
  tomorrowAvailable = false;
  lastFetchAttempt = 0;  // makes loop()'s fetch-due check true on the very next cycle
}