/*
====================================================================
  ESP_dynamic_prices_led_display — quarter-hour price LED indicator
  Version: v3 (normal + verbose logging with auto-escalation)
====================================================================

  PURPOSE
  -------
  Successor to the old ESP_LED + Elektriciteitsprijs_LEDs dzVents
  script:
    - Fetches its own quarter-hour prices from energy-charts.info
      (raw EPEX NL, excl. VAT) and calculates the consumer price
      itself (see CONSUMER PRICE below) — no longer dependent on
      Enever's all-inclusive price sensor.
    - Drives the same red/green LED logic as before, now with five
      named price zones instead of bare numeric thresholds:
        gebied_negatief   : price < grens_negatief        -> green BLINKS
        gebied_laag       : grens_negatief..grens_laag    -> green ON
        gebied_midden     : grens_laag..grens_midden      -> green+red ON
        gebied_hoog       : grens_midden..grens_hoog      -> red ON
        gebied_zeer_hoog  : price > grens_hoog             -> red BLINKS
    - Solar-power override (P1, via MQTT): green is forced at least
      ON from a configured export threshold, ONLY in the zones where
      red would otherwise light up (midden/hoog/zeer_hoog) — see P1
      below.
    - Thresholds are configurable via a built-in web interface
      (esp-led.local)
    - Publishes the current quarter-hour price + zone + export power
      as JSON on MQTT, for reuse within Domoticz.

  WIFI: HARDCODED, NO CAPTIVE PORTAL (deliberate, after testing)
  -----------------------------------------------------------
  An earlier version used WiFiManager for self-contained WiFi
  provisioning (captive portal). That proved unreliable on this
  ESP8266: even with the exact same, verified-correct SSID/password,
  the connection via WiFiManager kept failing, while a plain
  WiFi.begin() with the same credentials always worked flawlessly
  (as in the original ESP_LED sketch). Conclusion: WiFiManager on
  ESP8266 turned out not to be a good fit for this project. Hence the
  return to hardcoded credentials in code (see include/secrets.h) —
  copy secrets.h.example to secrets.h and fill in your own credentials
  before flashing (that local file is in .gitignore and therefore
  never ends up on GitHub).

  P1 / SOLAR POWER (via existing Domoticz MQTT, no dedicated dongle input)
  --------------------------------------------------------------------------
  We subscribe to the existing Domoticz MQTT output topic (default
  RPI4/out, configurable in the web interface). That topic publishes
  EVERY device message, so we filter ourselves strictly on "idx":1
  (P1 Smart Meter) and read out svalue6 (grid export in Watts) — see
  mqttBericht(). NO hysteresis (deliberate choice): every evaluation
  cycle recalculates the override fresh from the most recently
  received value, without holding any intermediate state. This is
  explicitly done to avoid a class of bugs observed with the old
  dzVents setup (export power 2700W, well above the threshold, but
  the green LED stayed off regardless) — without stored intermediate
  state, a stale/stuck status can no longer occur here.

  CONSUMER PRICE
  ---------------
  energy-charts.info supplies the bare EPEX day-ahead price, excl.
  VAT. Consumer price (ct/kWh) = (EPEX_excl_VAT_ct × 1.21) + 2 ct
  (supply cost, incl. VAT) + 11.085 ct/kWh (energy tax, incl. VAT).
  All thresholds in the web interface AND everything that is shown or
  published are expressed in consumer-price terms — see
  consumentenPrijsCt().

  QUARTER-HOUR PRICES & DST
  -----------------------
  energy-charts.info already delivers 15-minute granularity. On the
  day of the daylight-saving transition, a day has 92 or 100 quarter
  hours instead of 96. Deliberate, simple solution (agreed with
  Hein): vulGatenOp() fills every missing quarter hour (including the
  "extra" hour when switching back to winter time) with the last
  known value before it. One inaccurate hour, one day per year, no
  separate DST logic needed.

  HTTPS
  -----
  WiFiClientSecure::setInsecure() — no certificate validation.
  Deliberately chosen (agreed with Hein): a pragmatic, low-maintenance
  choice for this kind of embedded project; energy-charts.info is a
  read-only, public, non-sensitive data source.

  LOGGING: NORMAL VS. VERBOSE (new in v3)
  -----------------------------------------------
  Background: energy-charts.info occasionally (investigated: no
  fixed/documented rate limit, but this free public service does have
  a known occasional error rate) returns a valid but empty/incomplete
  JSON response. That led to hours without a graph/LED data without
  us being able to see what exactly was going wrong.

  Solution: two logging levels, both visible on the Debug page.
    - Normal log (debugLog): as before, always active, concise.
    - Verbose log (debugLogUitgebreid): HTTP status line, all
      response headers, and a heap snapshot right before JSON
      parsing. Only populated when uitgebreideLoggingActief is true.
  Verbose logging turns ON:
    - manually, via a button on the Debug page, or
    - automatically, after AUTO_UITGEBREID_DREMPEL (2) consecutive
      failed fetch attempts for "today" (i.e. after 30 minutes
      without valid data) — with a clear line in the normal log.
  Once automatically enabled, verbose logging stays ON until manually
  turned off (so the recovery moment isn't missed). Not persisted
  across a reboot — deliberately simple, a reboot is a fresh
  diagnostic session anyway.
  Deliberate choice: we log the HTTP headers, not the raw JSON body.
  The existing JSON filter (unix_seconds/price) saves memory by
  discarding everything else while parsing; the headers already give
  the most important diagnostic signal (status code, content-length,
  transfer-encoding) without giving up that memory saving.
  The retry interval deliberately stays at 15 minutes (agreed with
  Hein): no more aggressive polling of a free public service without
  a documented rate limit.
====================================================================
*/

#include <Arduino.h>
#include <time.h>
#include <LittleFS.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "secrets.h"   // WIFI_SSID / WIFI_WACHTWOORD — local file, not in git (see .gitignore)

#ifdef ESP8266
  #include <ESP8266WiFi.h>
  #include <ESP8266WebServer.h>
  #include <ESP8266mDNS.h>
  #include <WiFiClientSecureBearSSL.h>
  typedef ESP8266WebServer WebServerType;
#else
  #include <WiFi.h>
  #include <WebServer.h>
  #include <ESPmDNS.h>
  #include <WiFiClientSecure.h>
  typedef WebServer WebServerType;
#endif

// ===================== PINS =====================
#ifdef ESP8266
  #define PIN_ROOD  12   // D6 on NodeMCU numbering — same as the old ESP_LED
  #define PIN_GROEN 13   // D7 on NodeMCU numbering
#else
  // ESP32: not yet tested on real hardware — TODO validate/adjust once an
  // actual ESP32 board with this wiring is available.
  #define PIN_ROOD  25
  #define PIN_GROEN 26
#endif

#define HOSTNAME "esp-led"   // -> reachable as esp-led.local

// ===================== CONFIG (persistent, LittleFS) =====================
struct Config {
  char  mqtt_broker[40]    = "192.168.2.110";
  uint16_t mqtt_port       = 1883;
  char  mqtt_topic_out[64] = "esp_led/prijs";
  char  mqtt_topic_p1[64]  = "RPI4/out";  // Domoticz/Home Assistant MQTT output; we filter ourselves on idx==1
  float grens_negatief     = 14.0f;   // ct/kWh consumer price — below this: gebied_negatief
  float grens_laag         = 23.0f;   // up to and incl.: gebied_laag
  float grens_midden       = 30.0f;   // up to and incl.: gebied_midden
  float grens_hoog         = 45.0f;   // up to and incl.: gebied_hoog; above: gebied_zeer_hoog
  float grens_zonnestroom_watt = 1250.0f;  // export power from which green is forced "on" (no hysteresis)
  float opslag_ct           = 2.0f;      // provider supply cost/markup, incl. VAT — configurable
  float energiebelasting_ct = 11.085f;   // energy tax, incl. VAT — configurable
};

Config config;
const char* CONFIG_PATH = "/config.json";

void configLaden() {
  if (!LittleFS.exists(CONFIG_PATH)) {
    Serial.println("Geen config.json gevonden — gebruik standaardwaarden");
    return;
  }
  File f = LittleFS.open(CONFIG_PATH, "r");
  if (!f) {
    Serial.println("Kan config.json niet openen — gebruik standaardwaarden");
    return;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.print("config.json parse-fout: ");
    Serial.println(err.c_str());
    return;
  }
  strlcpy(config.mqtt_broker, doc["mqtt_broker"] | config.mqtt_broker, sizeof(config.mqtt_broker));
  config.mqtt_port = doc["mqtt_port"] | config.mqtt_port;
  strlcpy(config.mqtt_topic_out, doc["mqtt_topic_out"] | config.mqtt_topic_out, sizeof(config.mqtt_topic_out));
  strlcpy(config.mqtt_topic_p1, doc["mqtt_topic_p1"] | config.mqtt_topic_p1, sizeof(config.mqtt_topic_p1));
  config.grens_negatief = doc["grens_negatief"] | config.grens_negatief;
  config.grens_laag     = doc["grens_laag"]     | config.grens_laag;
  config.grens_midden   = doc["grens_midden"]   | config.grens_midden;
  config.grens_hoog     = doc["grens_hoog"]     | config.grens_hoog;
  config.grens_zonnestroom_watt = doc["grens_zonnestroom_watt"] | config.grens_zonnestroom_watt;
  config.opslag_ct           = doc["opslag_ct"]           | config.opslag_ct;
  config.energiebelasting_ct = doc["energiebelasting_ct"] | config.energiebelasting_ct;
  Serial.println("config.json geladen");
}

void configOpslaan() {
  JsonDocument doc;
  doc["mqtt_broker"]     = config.mqtt_broker;
  doc["mqtt_port"]       = config.mqtt_port;
  doc["mqtt_topic_out"]  = config.mqtt_topic_out;
  doc["mqtt_topic_p1"]   = config.mqtt_topic_p1;
  doc["grens_negatief"]  = config.grens_negatief;
  doc["grens_laag"]      = config.grens_laag;
  doc["grens_midden"]    = config.grens_midden;
  doc["grens_hoog"]      = config.grens_hoog;
  doc["grens_zonnestroom_watt"] = config.grens_zonnestroom_watt;
  doc["opslag_ct"]            = config.opslag_ct;
  doc["energiebelasting_ct"]  = config.energiebelasting_ct;

  File f = LittleFS.open(CONFIG_PATH, "w");
  if (!f) {
    Serial.println("Kan config.json niet schrijven!");
    return;
  }
  serializeJson(doc, f);
  f.close();
  Serial.println("config.json opgeslagen");
}

// ===================== GLOBALS =====================
WebServerType webServer(80);
WiFiClient    mqttNetClient;
PubSubClient  mqttClient(mqttNetClient);

// P1/solar power — updated via MQTT (RPI4/out, idx==1, svalue6 = export power in Watts).
// NO hysteresis (deliberate choice): every evaluation recalculates the override
// fresh from the most recently received value, without remembering intermediate
// state. That rules out a whole class of bugs as observed with the old dzVents
// setup (export power 2700W, well above the threshold, but the green LED stayed
// off regardless) — one likely cause of that was precisely a lingering/stale
// intermediate state that wasn't updated correctly. Not holding state here means
// that can't happen.
float terugleveringWatt = 0.0f;
bool  p1DataOntvangen = false;

// ===================== DEBUG LOG (for the debug page) =====================
// Starts filling from the moment WiFi is connected (before that there's no web
// server to view it anyway). Capped at DEBUG_LOG_MAX characters, oldest lines
// drop off — prevents unbounded memory growth on a device with only ~40KB free
// heap.
#define DEBUG_LOG_MAX 2000
String debugLog = "";

void debugLogVoeg(const String& regel) {
  debugLog += "[" + String(millis() / 1000) + "s] " + regel + "\n";
  if (debugLog.length() > DEBUG_LOG_MAX) {
    // Trim the oldest lines, up to the next newline after the cut point, so we
    // never start mid-line.
    int afkapPunt = debugLog.length() - DEBUG_LOG_MAX;
    int volgendeNewline = debugLog.indexOf('\n', afkapPunt);
    if (volgendeNewline >= 0) {
      debugLog = "...(oudere regels afgekapt)...\n" + debugLog.substring(volgendeNewline + 1);
    }
  }
}

// ===================== VERBOSE LOGGING (new in v3) =====================
// See the explanation at the top of this file ("LOGGING: NORMAL VS. VERBOSE").
bool uitgebreideLoggingActief = false;
int  opeenvolgendeMislukkingen = 0;
const int AUTO_UITGEBREID_DREMPEL = 2;  // after this many failed attempts, verbose logging turns on automatically

#define DEBUG_LOG_UITGEBREID_MAX 4000
String debugLogUitgebreid = "";

void debugLogUitgebreidVoeg(const String& regel) {
  if (!uitgebreideLoggingActief) return;  // silently do nothing while verbose logging is off
  debugLogUitgebreid += "[" + String(millis() / 1000) + "s] " + regel + "\n";
  if (debugLogUitgebreid.length() > DEBUG_LOG_UITGEBREID_MAX) {
    int afkapPunt = debugLogUitgebreid.length() - DEBUG_LOG_UITGEBREID_MAX;
    int volgendeNewline = debugLogUitgebreid.indexOf('\n', afkapPunt);
    if (volgendeNewline >= 0) {
      debugLogUitgebreid = "...(oudere regels afgekapt)...\n" + debugLogUitgebreid.substring(volgendeNewline + 1);
    }
  }
}

// Quarter-hour prices: index = hour*4 + (minute/15), 0..99 (room for DST day length).
// NAN = no valid value at that position.
#define KWARTIEREN_PER_DAG 100
float prijzenVandaag[KWARTIEREN_PER_DAG];
float prijzenMorgen[KWARTIEREN_PER_DAG];
bool  morgenBeschikbaar = false;
String huidigeDatum = "";   // "YYYY-MM-DD" for prijzenVandaag

unsigned long laatsteFetchPoging = 0;
const unsigned long FETCH_INTERVAL_MS = 15UL * 60UL * 1000UL;  // try every 15 min

// LED state (same pattern as the old ESP_LED)
bool roodAan = false, groenAan = false;
bool roodKnippert = false, groenKnippert = false;
unsigned long laatsteBlinkWissel = 0;
const unsigned long BLINK_INTERVAL_MS = 2000;  // slow blink, as agreed
bool blinkState = false;

// Fallback: no WiFi / no valid price data -> both LEDs blink
bool fallbackModus = false;

// ===================== TIME =====================
void tijdInstellen() {
  // Europe/Amsterdam with automatic summer/winter time (POSIX TZ string)
  configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "time.nist.gov");
}

bool tijdBeschikbaar(struct tm &tijdNu) {
  time_t nu = time(nullptr);
  if (nu < 100000) return false;  // no NTP sync yet
  localtime_r(&nu, &tijdNu);

  static bool syncGemeld = false;
  if (!syncGemeld) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tijdNu);
    Serial.print("NTP-tijd gesynchroniseerd: ");
    Serial.println(buf);
    debugLogVoeg("NTP-tijd gesynchroniseerd: " + String(buf));
    syncGemeld = true;
  }

  return true;
}

int kwartierIndex(const struct tm &t) {
  int idx = t.tm_hour * 4 + (t.tm_min / 15);
  if (idx < 0) idx = 0;
  if (idx >= KWARTIEREN_PER_DAG) idx = KWARTIEREN_PER_DAG - 1;
  return idx;
}

String datumString(const struct tm &t) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  return String(buf);
}

// ===================== FETCHING PRICES (energy-charts.info) =====================

void vulGatenOp(float *doel);  // forward declaration, defined further below

// Fills 'doel' (array of KWARTIEREN_PER_DAG floats, pre-set to NAN) with
// quarter-hour prices (€/kWh) for the given day. Returns true on success.
bool haalPrijzenOp(const String &datum, float *doel) {
  debugLogVoeg("Prijzen ophalen voor " + datum + " ...");
#ifdef ESP8266
  std::unique_ptr<BearSSL::WiFiClientSecure> client(new BearSSL::WiFiClientSecure);
#else
  std::unique_ptr<WiFiClientSecure> client(new WiFiClientSecure);
#endif
  client->setInsecure();  // deliberate choice, see header explanation
#ifdef ESP8266
  // Known ESP8266/BearSSL memory fix: by default BearSSL reserves ~16KB per
  // direction for TLS buffers, which — at a busy moment (WebServer + MQTT + JSON
  // already active) — can cause connect() to fail from memory pressure, even
  // before talking to the server. Smaller buffers (1KB/1KB here) work fine for
  // this kind of API response and use much less RAM.
  client->setBufferSizes(1024, 1024);
#endif

  // day+1 as 'end' — the API then returns exactly that one day
  time_t t = 0;
  struct tm tmDatum = {};
  strptime(datum.c_str(), "%Y-%m-%d", &tmDatum);
  t = mktime(&tmDatum);
  t += 24 * 3600;
  struct tm tmVolgende;
  localtime_r(&t, &tmVolgende);
  String eindDatum = datumString(tmVolgende);

  String url = "https://api.energy-charts.info/price?bzn=NL&start=" + datum + "&end=" + eindDatum;

  Serial.print("Ophalen: ");
  Serial.println(url);
  debugLogVoeg("Vrij heap vóór connect: " + String((unsigned)ESP.getFreeHeap()) + " bytes");

  WiFiClient *netClient = client.get();
  if (!netClient->connect("api.energy-charts.info", 443)) {
    Serial.println("Verbinden met energy-charts.info mislukt");
#ifdef ESP8266
    char sslFout[128];
    client->getLastSSLError(sslFout, sizeof(sslFout));
    Serial.print("BearSSL-foutdetail: ");
    Serial.println(sslFout);
    debugLogVoeg("FOUT: verbinden mislukt (" + datum + "), BearSSL-detail: " + String(sslFout));
#else
    debugLogVoeg("FOUT: verbinden met energy-charts.info mislukt (" + datum + ")");
#endif
    return false;
  }

  // Simple manual HTTPS GET (no HTTPClient dependency, KIS)
  netClient->print(String("GET /price?bzn=NL&start=") + datum + "&end=" + eindDatum +
                    " HTTP/1.1\r\n" +
                    "Host: api.energy-charts.info\r\n" +
                    "Connection: close\r\n\r\n");

  unsigned long timeoutStart = millis();
  while (netClient->connected() && !netClient->available()) {
    if (millis() - timeoutStart > 10000) {
      Serial.println("Timeout bij wachten op response");
      debugLogVoeg("FOUT: timeout bij wachten op response energy-charts.info (" + datum + ")");
      return false;
    }
    delay(10);
  }

  // Read headers until the blank line. In verbose-logging mode we log every
  // header line (incl. the status line) — that's exactly the info needed to
  // tell a 429/500/empty-body response apart from a normal 200 OK that just
  // happens to have empty price data.
  bool eersteRegel = true;
  while (netClient->connected()) {
    String line = netClient->readStringUntil('\n');
    if (eersteRegel) {
      debugLogUitgebreidVoeg("HTTP-statusregel: " + line);
      eersteRegel = false;
    } else if (line != "\r" && line.length() > 0) {
      debugLogUitgebreidVoeg("Header: " + line);
    }
    if (line == "\r") break;
  }
  debugLogUitgebreidVoeg("Vrij heap na headers, vóór JSON-parse: " + String((unsigned)ESP.getFreeHeap()) + " bytes");

  // JSON filter: only parse unix_seconds and price, saves a lot of memory
  JsonDocument filter;
  filter["unix_seconds"] = true;
  filter["price"] = true;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, *netClient, DeserializationOption::Filter(filter));
  netClient->stop();

  if (err) {
    Serial.print("JSON parse-fout prijzen: ");
    Serial.println(err.c_str());
    debugLogVoeg("FOUT: JSON parse-fout (" + datum + "): " + String(err.c_str()));
    return false;
  }

  JsonArray ts = doc["unix_seconds"];
  JsonArray pr = doc["price"];
  if (ts.isNull() || pr.isNull() || ts.size() == 0 || ts.size() != pr.size()) {
    Serial.println("Geen bruikbare prijsdata in response");
    debugLogVoeg("FOUT: geen bruikbare prijsdata in response (" + datum + ")");
    debugLogUitgebreidVoeg("Lege/ongeldige prijsdata: ts.size()=" + String(ts.size()) + ", pr.size()=" + String(pr.size()));
    return false;
  }

  int aantalGevuld = 0;
  for (size_t i = 0; i < ts.size(); i++) {
    time_t sec = ts[i].as<time_t>();
    float prijsMwh = pr[i].as<float>();
    struct tm tItem;
    localtime_r(&sec, &tItem);
    if (datumString(tItem) != datum) continue;  // edge point outside the requested day
    int idx = kwartierIndex(tItem);
    doel[idx] = prijsMwh / 1000.0f;  // EUR/MWh -> EUR/kWh
    aantalGevuld++;
  }

  Serial.printf("Prijzen %s: %d kwartierpunten ontvangen\n", datum.c_str(), aantalGevuld);
  debugLogVoeg("Prijzen " + datum + ": " + String(aantalGevuld) + " kwartierpunten ontvangen");

  if (aantalGevuld > 0) vulGatenOp(doel);

  return aantalGevuld > 0;
}

// Fills missing quarter hours (NAN) with the last known value before them.
// Covers both the DST transition (92 instead of 96 quarter hours -> the
// "extra" hour when switching back to winter time doesn't exist in the source
// data) and any loose gaps in the API response. Deliberate, simple choice
// (agreed with Hein): one wrong hour is less bad than extra complexity for one
// day a year.
void vulGatenOp(float *doel) {
  float laatsteWaarde = NAN;
  for (int i = 0; i < KWARTIEREN_PER_DAG; i++) {
    if (!isnan(doel[i])) {
      laatsteWaarde = doel[i];
    } else if (!isnan(laatsteWaarde)) {
      doel[i] = laatsteWaarde;
    }
    // Stays NAN if there hasn't been a single value yet (start of the day) —
    // that resolves itself once the first real value comes in.
  }
}

void prijzenBijwerken() {
  struct tm tijdNu;
  if (!tijdBeschikbaar(tijdNu)) {
    Serial.println("Tijd nog niet gesynchroniseerd — prijzen ophalen uitgesteld");
    return;
  }

  String vandaag = datumString(tijdNu);

  // New day: clear the "today" array, or roll "tomorrow" data over to "today"
  if (huidigeDatum != vandaag) {
    if (morgenBeschikbaar) {
      memcpy(prijzenVandaag, prijzenMorgen, sizeof(prijzenVandaag));
      Serial.println("Middernacht-overgang: 'morgen'-data wordt 'vandaag'");
      debugLogVoeg("Middernacht-overgang naar " + vandaag + ": 'morgen'-data wordt 'vandaag'");
    } else {
      for (int i = 0; i < KWARTIEREN_PER_DAG; i++) prijzenVandaag[i] = NAN;
      debugLogVoeg("Middernacht-overgang naar " + vandaag + ": geen 'morgen'-data klaarstaand, opnieuw ophalen");
    }
    for (int i = 0; i < KWARTIEREN_PER_DAG; i++) prijzenMorgen[i] = NAN;
    morgenBeschikbaar = false;
    huidigeDatum = vandaag;
  }

  // "Today" not (fully) available yet? Try to fetch it.
  // Track whether this succeeds: after repeated failure, verbose logging turns
  // on automatically (see AUTO_UITGEBREID_DREMPEL), and on recovery a clear
  // line is added to the normal log.
  bool vandaagLeeg = isnan(prijzenVandaag[kwartierIndex(tijdNu)]);
  if (vandaagLeeg) {
    bool gelukt = haalPrijzenOp(vandaag, prijzenVandaag);
    if (gelukt) {
      if (opeenvolgendeMislukkingen > 0) {
        debugLogVoeg("Data-ophalen hersteld na " + String(opeenvolgendeMislukkingen) + " mislukte poging(en)");
      }
      opeenvolgendeMislukkingen = 0;
    } else {
      opeenvolgendeMislukkingen++;
      if (opeenvolgendeMislukkingen == AUTO_UITGEBREID_DREMPEL && !uitgebreideLoggingActief) {
        uitgebreideLoggingActief = true;
        debugLogVoeg("Uitgebreide logging automatisch geactiveerd na " + String(opeenvolgendeMislukkingen) +
                     " mislukte pogingen (" + String(opeenvolgendeMislukkingen * 15) + " min zonder geldige data)");
      }
    }
  }

  // Fetch "tomorrow" from 13:20 onward (same moment as the existing Python
  // service), so there's no gap at midnight.
  if (!morgenBeschikbaar && (tijdNu.tm_hour > 13 || (tijdNu.tm_hour == 13 && tijdNu.tm_min >= 20))) {
    time_t t = mktime(&tijdNu) + 24 * 3600;
    struct tm tMorgen;
    localtime_r(&t, &tMorgen);
    String morgenStr = datumString(tMorgen);
    if (haalPrijzenOp(morgenStr, prijzenMorgen)) {
      morgenBeschikbaar = true;
    }
  }
}

// ===================== LED LOGIC =====================

enum Gebied { GEBIED_NEGATIEF, GEBIED_LAAG, GEBIED_MIDDEN, GEBIED_HOOG, GEBIED_ZEER_HOOG, GEBIED_ONBEKEND };

// Consumer price (ct/kWh) from the bare, excl.-VAT EPEX day-ahead price
// (EUR/kWh) fetched from energy-charts.info. Formula:
//   consumer price = (EPEX_excl_VAT * 1.21)              <- automatic, EPEX + VAT
//                     + config.opslag_ct                  <- configurable, provider supply cost/markup, incl. VAT
//                     + config.energiebelasting_ct         <- configurable, energy tax, incl. VAT
// Deliberately NOT included (scope choice): the monthly fixed connection fee
// and the government energy-tax refund — that would make things unnecessarily
// complex for this project's goal (a simple, directly usable price signal).
// All thresholds (config.grens_*) and everything shown/published are always
// in consumer-price terms — never the bare EPEX value directly.
float consumentenPrijsCt(float epexExBtwEurKwh) {
  float epexExBtwCt = epexExBtwEurKwh * 100.0f;
  return (epexExBtwCt * 1.21f) + config.opslag_ct + config.energiebelasting_ct;
}

Gebied bepaalGebied(float epexExBtwEurKwh) {
  float ct = consumentenPrijsCt(epexExBtwEurKwh);
  if (ct < config.grens_negatief) return GEBIED_NEGATIEF;
  if (ct <= config.grens_laag)    return GEBIED_LAAG;
  if (ct <= config.grens_midden)  return GEBIED_MIDDEN;
  if (ct <= config.grens_hoog)    return GEBIED_HOOG;
  return GEBIED_ZEER_HOOG;
}

const char* gebiedNaam(Gebied g) {
  switch (g) {
    case GEBIED_NEGATIEF:  return "gebied_negatief";
    case GEBIED_LAAG:      return "gebied_laag";
    case GEBIED_MIDDEN:    return "gebied_midden";
    case GEBIED_HOOG:      return "gebied_hoog";
    case GEBIED_ZEER_HOOG: return "gebied_zeer_hoog";
    default:               return "onbekend";
  }
}

void ledsBijwerken() {
  struct tm tijdNu;
  bool geenTijd = !tijdBeschikbaar(tijdNu);

  float huidigePrijs = NAN;
  if (!geenTijd) {
    huidigePrijs = prijzenVandaag[kwartierIndex(tijdNu)];
  }

  fallbackModus = geenTijd || isnan(huidigePrijs);

  if (fallbackModus) {
    // No WiFi/time/price data: both LEDs blink (agreed fallback behaviour)
    roodKnippert = true;
    groenKnippert = true;
    roodAan = false;
    groenAan = false;
  } else {
    Gebied g = bepaalGebied(huidigePrijs);
    switch (g) {
      case GEBIED_NEGATIEF:
        groenKnippert = true;  groenAan = false;
        roodKnippert = false;  roodAan = false;
        break;
      case GEBIED_LAAG:
        groenKnippert = false; groenAan = true;
        roodKnippert = false;  roodAan = false;
        break;
      case GEBIED_MIDDEN:
        groenKnippert = false; groenAan = true;
        roodKnippert = false;  roodAan = true;
        break;
      case GEBIED_HOOG:
        groenKnippert = false; groenAan = false;
        roodKnippert = false;  roodAan = true;
        break;
      case GEBIED_ZEER_HOOG:
        groenKnippert = false; groenAan = false;
        roodKnippert = true;   roodAan = false;
        break;
      default:
        break;
    }

    // Solar-power override: force green at least "on", but ONLY in the zones
    // where red would otherwise be lit (gebied_midden/hoog/zeer_hoog) — not in
    // gebied_laag (green is already on there) and not in gebied_negatief
    // (green is already blinking there, and "blinking" is the best possible
    // signal, so nothing to override). No hysteresis: every cycle this is
    // freshly recalculated from terugleveringWatt, so there's no intermediate
    // state that can "get stuck" like in the old dzVents setup.
    bool overrideMogelijkInDitGebied = (g == GEBIED_MIDDEN || g == GEBIED_HOOG || g == GEBIED_ZEER_HOOG);
    if (p1DataOntvangen && terugleveringWatt >= config.grens_zonnestroom_watt && overrideMogelijkInDitGebied) {
      groenAan = true;
    }
  }

  if (millis() - laatsteBlinkWissel > BLINK_INTERVAL_MS) {
    laatsteBlinkWissel = millis();
    blinkState = !blinkState;
  }

  digitalWrite(PIN_ROOD,  roodKnippert  ? blinkState : roodAan);
  digitalWrite(PIN_GROEN, groenKnippert ? blinkState : groenAan);
}

// ===================== MQTT =====================

// Receives messages on ALL subscribed topics (currently only mqtt_topic_p1,
// i.e. RPI4/out). Domoticz publishes every device message there, so we filter
// ourselves strictly on idx==1 (P1 Smart Meter) and read out svalue6 (grid
// export in Watts).
void mqttBericht(char* topic, byte* payload, unsigned int length) {
  JsonDocument filter;
  filter["idx"] = true;
  filter["svalue6"] = true;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload, length, DeserializationOption::Filter(filter));
  if (err) return;

  int idx = doc["idx"] | -1;
  if (idx != 1) return;  // only the P1 Smart Meter, ignore all other RPI4/out messages

  // svalue6 arrives as a JSON string (e.g. "1290"); ArduinoJson correctly
  // parses this into a number via .as<float>().
  if (doc["svalue6"].isNull()) return;
  terugleveringWatt = doc["svalue6"].as<float>();
  if (!p1DataOntvangen) {
    debugLogVoeg("Eerste P1-bericht ontvangen, teruglevering=" + String(terugleveringWatt, 0) + "W");
  }
  p1DataOntvangen = true;
}

void mqttPublicerenIndienNodig() {
  static int laatsteGepubliceerdeKwartier = -1;
  static String laatsteGepubliceerdeDatum = "";

  struct tm tijdNu;
  if (!tijdBeschikbaar(tijdNu) || fallbackModus) return;

  int idx = kwartierIndex(tijdNu);
  String vandaag = datumString(tijdNu);
  if (idx == laatsteGepubliceerdeKwartier && vandaag == laatsteGepubliceerdeDatum) {
    return;  // already published for this quarter hour, avoid spamming
  }

  float epexPrijs = prijzenVandaag[idx];
  if (isnan(epexPrijs)) return;

  float prijsCt = consumentenPrijsCt(epexPrijs);
  Gebied g = bepaalGebied(epexPrijs);

  JsonDocument doc;
  char tijdStr[10];
  snprintf(tijdStr, sizeof(tijdStr), "%02d:%02d", (idx / 4), (idx % 4) * 15);
  doc["datum"]           = vandaag;
  doc["kwartier"]        = tijdStr;
  doc["prijs_cent_kwh"]  = prijsCt;             // consumer price, incl. VAT/markup/energy tax
  doc["epex_cent_kwh"]   = epexPrijs * 100.0f;  // bare EPEX excl. VAT, for reference
  doc["gebied"]          = gebiedNaam(g);
  doc["teruglevering_w"] = terugleveringWatt;

  String payload;
  serializeJson(doc, payload);

  if (mqttClient.connected()) {
    mqttClient.publish(config.mqtt_topic_out, payload.c_str(), true);  // retained
    Serial.print("MQTT gepubliceerd: ");
    Serial.println(payload);
    laatsteGepubliceerdeKwartier = idx;
    laatsteGepubliceerdeDatum = vandaag;
  }
}

void mqttVerbinden() {
  if (mqttClient.connected()) return;
  static unsigned long laatstePoging = 0;
  if (millis() - laatstePoging < 5000) return;  // non-blocking, try at most every 5s
  laatstePoging = millis();

  mqttClient.setServer(config.mqtt_broker, config.mqtt_port);
  Serial.print("MQTT verbinden met ");
  Serial.print(config.mqtt_broker);
  Serial.print(":");
  Serial.print(config.mqtt_port);
  Serial.print(" ... ");
  // Without username/password (agreed choice)
  if (mqttClient.connect(HOSTNAME)) {
    Serial.println("OK");
    mqttClient.subscribe(config.mqtt_topic_p1);
    Serial.print("Geabonneerd op: ");
    Serial.println(config.mqtt_topic_p1);
    debugLogVoeg("MQTT verbonden met " + String(config.mqtt_broker) + ":" + String(config.mqtt_port) +
                 ", geabonneerd op " + String(config.mqtt_topic_p1));
  } else {
    Serial.print("mislukt, state=");
    Serial.println(mqttClient.state());
    debugLogVoeg("MQTT verbinden mislukt, state=" + String(mqttClient.state()));
  }
}

// ===================== WEB INTERFACE =====================
// NOTE: all on-screen text below (the HTML strings) is intentionally kept in
// Dutch — this interface is used day-to-day by Dutch-speaking household
// members on esp-led.local. Only the surrounding code comments in this file
// are in English.

// Colour per zone, used in both the status card and the graph — a single
// place to change if the colours ever need to change.
const char* gebiedKleur(Gebied g) {
  switch (g) {
    case GEBIED_NEGATIEF:  return "#00c853";  // extra bright green — "blinking", best signal
    case GEBIED_LAAG:      return "#66bb6a";  // green
    case GEBIED_MIDDEN:    return "#ffb300";  // orange — green+red
    case GEBIED_HOOG:      return "#e53935";  // red
    case GEBIED_ZEER_HOOG: return "#8e0000";  // dark red — "blinking"
    default:               return "#999999";
  }
}

// Determines whether all startup dependencies are in order. As long as that's
// not the case, "/" shows the debug page instead of the graph — see
// handleRoot().
bool allesInOrde() {
  struct tm tijdNu;
  return tijdBeschikbaar(tijdNu) && mqttClient.connected() && p1DataOntvangen;
}

// Shared <head> + navigation (4 tabs), to avoid duplicating work between pages.
String htmlHeaderEnNav(const String& titel, const String& actievePagina) {
  String html = "<!DOCTYPE html><html><head><meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<title>esp-price-led — " + titel + "</title>";
  html += "<style>body{font-family:Arial;max-width:520px;margin:16px auto;padding:0 12px;font-size:15px;}";
  html += "h2{margin:0 0 8px 0;}";
  html += "label{display:block;margin-top:10px;font-weight:bold;}";
  html += "input{width:100%;padding:5px;box-sizing:border-box;}";
  html += "button{margin-top:14px;padding:8px 18px;}";
  html += ".status{background:#f4f4f4;padding:10px;border-radius:6px;margin-bottom:12px;font-size:14px;}";
  html += "nav{margin-bottom:12px;border-bottom:1px solid #ddd;padding-bottom:8px;}";
  html += "nav a{margin-right:14px;text-decoration:none;color:#1565c0;font-weight:bold;font-size:14px;}";
  html += "nav a.actief{color:#000;text-decoration:underline;}";
  html += ".rij{display:flex;align-items:center;justify-content:space-between;margin-top:6px;gap:8px;}";
  html += ".rij label{flex:1;font-weight:normal;margin:0;font-size:14px;}";
  html += ".rij input{flex:0 0 150px;width:150px;margin:0;padding:5px;}";
  html += "fieldset{margin-top:14px;border:1px solid #ddd;border-radius:6px;}";
  html += "legend{font-weight:bold;padding:0 6px;}";
  html += "</style></head><body>";
  html += "<h2>esp-price-led</h2>";
  html += "<nav>";
  html += "<a href='/'"          + String(actievePagina == "grafiek"      ? " class='actief'" : "") + ">Grafiek</a>";
  html += "<a href='/uitleg'"    + String(actievePagina == "uitleg"       ? " class='actief'" : "") + ">Uitleg</a>";
  html += "<a href='/instellingen'" + String(actievePagina == "instellingen" ? " class='actief'" : "") + ">Instellingen</a>";
  html += "<a href='/debug'"     + String(actievePagina == "debug"        ? " class='actief'" : "") + ">Debug</a>";
  html += "</nav>";
  return html;
}

// ---- Graph page (default tab): just the graph + a short explanation, day/date
// and an hour axis (0/6/12/24) — no external library, simple canvas drawing ----
String htmlGrafiekPagina() {
  struct tm tijdNu;
  bool heeftTijd = tijdBeschikbaar(tijdNu);

  String html = htmlHeaderEnNav("grafiek", "grafiek");

  static const char* dagnamen[] = {"zondag","maandag","dinsdag","woensdag","donderdag","vrijdag","zaterdag"};
  if (heeftTijd) {
    char datumBuf[16];
    snprintf(datumBuf, sizeof(datumBuf), "%02d-%02d-%04d", tijdNu.tm_mday, tijdNu.tm_mon + 1, tijdNu.tm_year + 1900);
    html += "<p style='font-weight:bold;margin:0 0 8px 0;'>" + String(dagnamen[tijdNu.tm_wday]) + " " + String(datumBuf) + "</p>";
  }

  // Min/max/current consumer price for today, as a simple text line.
  {
    float minCt = NAN, maxCt = NAN, huidigCt = NAN;
    for (int i = 0; i < KWARTIEREN_PER_DAG; i++) {
      if (isnan(prijzenVandaag[i])) continue;
      float ct = consumentenPrijsCt(prijzenVandaag[i]);
      if (isnan(minCt) || ct < minCt) minCt = ct;
      if (isnan(maxCt) || ct > maxCt) maxCt = ct;
    }
    if (heeftTijd && !isnan(prijzenVandaag[kwartierIndex(tijdNu)])) {
      huidigCt = consumentenPrijsCt(prijzenVandaag[kwartierIndex(tijdNu)]);
    }
    if (!isnan(minCt)) {
      html += "<p style='font-size:14px;margin:0 0 8px 0;'>";
      if (!isnan(huidigCt)) html += "Nu: <b>" + String(huidigCt, 1) + " ct/kWh</b> &nbsp;·&nbsp; ";
      html += "Laagste: " + String(minCt, 1) + " ct/kWh &nbsp;·&nbsp; Hoogste: " + String(maxCt, 1) + " ct/kWh";
      html += "</p>";
    }
  }

  html += "<canvas id='grafiek' width='480' height='200' style='width:100%;background:#fafafa;border-radius:6px;'></canvas>";
  html += "<div style='display:flex;justify-content:space-between;color:#888;font-size:12px;padding:0 2px;'>";
  html += "<span>0</span><span>6</span><span>12</span><span>18</span><span>24</span></div>";

  html += "<script>";
  html += "const kwartieren=[";
  for (int i = 0; i < KWARTIEREN_PER_DAG; i++) {
    if (!isnan(prijzenVandaag[i])) {
      float ct = consumentenPrijsCt(prijzenVandaag[i]);
      Gebied g = bepaalGebied(prijzenVandaag[i]);
      html += "[" + String(ct, 2) + ",'" + String(gebiedKleur(g)) + "'],";
    } else {
      html += "null,";
    }
  }
  html += "];";
  html += "const huidigKwartier=" + String(heeftTijd ? kwartierIndex(tijdNu) : -1) + ";";
  html += "const c=document.getElementById('grafiek');const ctx=c.getContext('2d');";
  html += "const geldig=kwartieren.filter(k=>k!==null);";
  html += "if(geldig.length>0){";
  html += "const prijzen=geldig.map(k=>k[0]);";
  html += "const min=Math.min(...prijzen,0);const max=Math.max(...prijzen);";
  html += "const breedte=c.width/kwartieren.length;";
  html += "kwartieren.forEach((k,i)=>{if(k===null)return;";
  html += "const hoogte=(k[0]-min)/(max-min+0.001)*(c.height-20);";
  html += "ctx.fillStyle=k[1];";
  html += "ctx.fillRect(i*breedte,c.height-hoogte,breedte-1,hoogte);";
  html += "if(i===huidigKwartier){ctx.strokeStyle='#000';ctx.lineWidth=2;";
  html += "ctx.strokeRect(i*breedte,c.height-hoogte,breedte-1,hoogte);}";
  html += "});";
  html += "}else{ctx.fillText('Nog geen prijsdata beschikbaar',10,100);}";
  html += "</script>";

  html += "<p style='color:#888;font-size:12px;margin-top:8px;'>";
  html += "Elke staaf is een kwartier vandaag, kleur volgens hetzelfde gebied als de LED's ";
  html += "(groen=voordeel, rood=beter niet). Zwart omrand = huidig kwartier.";
  html += "</p>";

  html += "</body></html>";
  return html;
}

// ---- Explanation page: philosophy + meaning + hardware wiring ----
String htmlUitlegPagina() {
  String html = htmlHeaderEnNav("uitleg", "uitleg");

  html += "<p><b>LED-indicatie voor dynamische stroomprijzen</b></p>";
  html += "<p>De software stuurt een rode en een groene LED aan op een klein kastje met een ESP8266 ";
  html += "of ESP32. De leds geven in één oogopslag aan of het op dat moment gunstig is om ";
  html += "elektriciteit te gebruiken bij een dynamisch energiecontract. Je hoeft daarvoor niet ";
  html += "steeds een app of grafiek te bekijken.</p>";

  html += "<p><b>Betekenis van de LED's</b></p>";
  html += "<ul>";
  html += "<li>Groen: gunstig moment; gebruik gerust stroom.</li>";
  html += "<li>Rood: ongunstig moment; stel groot verbruik liever uit als dat kan.</li>";
  html += "<li>Groen en rood tegelijk: geen duidelijk voordeel of nadeel; gebruik stroom zoals je normaal zou doen.</li>";
  html += "<li>Knipperend groen: extra voordelig moment, bijvoorbeeld bij een zeer lage of zelfs negatieve stroomprijs.</li>";
  html += "<li>Knipperend rood: het duurste moment van de dag; stel verbruik bij voorkeur uit.</li>";
  html += "</ul>";

  html += "<p><b>Waarom een LED en geen grafiek?</b></p>";
  html += "<p>Een grafiek vraagt aandacht; een LED in je ooghoek niet. Niet iedereen in huis wil ";
  html += "voortdurend de stroomprijs volgen, maar een eenvoudig achtergrondsignaal helpt ongemerkt ";
  html += "om verbruik naar gunstige momenten te verschuiven. Een korte uitleg van de betekenis van ";
  html += "de kleuren is meestal voldoende.</p>";

  html += "<p><b>Zonnestroom-override</b></p>";
  html += "<p>Ook wanneer de stroomprijs normaal gesproken 'rood' zou zijn, kan de groene LED toch ";
  html += "gaan branden als je zonnepanelen op dat moment voldoende stroom terugleveren (gemeten via ";
  html += "de P1-meter). Je eigen opwek dekt dan een deel van het verbruik, waardoor de effectieve ";
  html += "kosten lager zijn. Deze override werkt alleen in situaties waarin normaal de rode LED zou ";
  html += "branden; bij groen verandert er niets.</p>";

  html += "<p><b>Waarom is de groene grens instelbaar?</b></p>";
  html += "<p>De financieel optimale grens is niet altijd de gedragsmatig optimale grens. Wanneer het ";
  html += "lampje te vaak rood aangeeft, bestaat de kans dat gebruikers het signaal gaan negeren. Door ";
  html += "de groene grens iets ruimer in te stellen, ontstaan meer positieve momenten. Dat maakt het ";
  html += "systeem prettiger in het dagelijks gebruik en vergroot de kans dat huisgenoten hun gedrag ";
  html += "daadwerkelijk aanpassen. Dit principe sluit aan bij inzichten uit de gedragspsychologie, ";
  html += "waarbij regelmatige positieve feedback vaak effectiever is dan een systeem dat vooral ";
  html += "beperkingen aangeeft.</p>";

  html += "<p><b>Wetenschappelijke onderbouwing</b></p>";
  html += "<p>Dit systeem is gebaseerd op het principe van ambient persuasive technology: subtiele ";
  html += "signalen in de omgeving die gedrag kunnen beïnvloeden zonder voortdurend aandacht te ";
  html += "vragen. Onderzoek laat zien dat eenvoudige lichtsignalen (zoals rood/groen) bij ";
  html += "energiebesparing effectiever kunnen zijn dan numerieke informatie, vooral wanneer ";
  html += "gebruikers weinig aandacht of mentale capaciteit hebben. Daarnaast sluiten dergelijke ";
  html += "signalen aan bij het concept van calm technology, waarbij informatie op de achtergrond ";
  html += "aanwezig is en alleen opvalt wanneer dat nodig is.</p>";
  html += "<ul style='font-size:14px;'>";
  html += "<li>Ham, J., &amp; Midden, C. (2010). Ambient persuasive technology needs little cognitive ";
  html += "effort: The differential effects of cognitive load on lighting feedback versus factual ";
  html += "feedback. In <i>Persuasive Technology, PERSUASIVE 2010</i>, LNCS vol. 6137, pp. 132–142. ";
  html += "Springer. Vergeleek rood/groen-lichtfeedback met numerieke energieterugkoppeling: ";
  html += "deelnemers met lichtfeedback bespaarden meer energie en ervoeren minder cognitieve ";
  html += "belasting — vrijwel exact deze toepassing.</li>";
  html += "<li>Weiser, M., &amp; Brown, J.S. (1995). <i>Designing Calm Technology</i>. Xerox PARC. Het ";
  html += "invloedrijke ontwerpprincipe waarop veel ambient-displayonderzoek is gebaseerd: informatie ";
  html += "moet op de achtergrond aanwezig zijn en pas aandacht vragen wanneer nodig.</li>";
  html += "</ul>";

  html += "<p><b>Grafiek op de webpagina</b></p>";
  html += "<p>Wie liever de actuele prijzen bekijkt, kan terecht op de <a href='/'>Grafiek</a>-pagina. ";
  html += "Daar staat een grafiek met de elektriciteitsprijzen per kwartier en een markering van de ";
  html += "actuele prijs. De weergegeven prijzen zijn exclusief vaste maandkosten en de teruggave ";
  html += "energiebelasting.</p>";

  html += "<p><b>Hardware-aansluiting</b></p>";
  html += "<p><u>ESP8266</u></p><ul>";
  html += "<li>Rode LED: D6 (GPIO12)</li>";
  html += "<li>Groene LED: D7 (GPIO13)</li>";
  html += "</ul>";
  html += "<p><u>ESP32</u></p><ul>";
  html += "<li>Rode LED: GPIO25</li>";
  html += "<li>Groene LED: GPIO26</li>";
  html += "</ul>";
  html += "<p style='font-size:14px;'>Deze GPIO's zijn geschikt als algemene uitgangspinnen en hebben ";
  html += "geen speciale boot-functie, in tegenstelling tot bijvoorbeeld GPIO0, GPIO2, GPIO12 en ";
  html += "GPIO15 (strapping-pinnen) of GPIO34 t/m GPIO39, die alleen als ingang gebruikt kunnen ";
  html += "worden.</p>";

  html += "</body></html>";
  return html;
}

// ---- Settings page: compact (mobile-friendly), incl. price breakdown ----
String htmlInstellingenPagina() {
  String html = htmlHeaderEnNav("instellingen", "instellingen");

  html += "<form method='POST' action='/instellingen'>";

  html += "<fieldset><legend>Prijsgrenzen (ct/kWh, consumentenprijs)</legend>";
  html += "<div class='rij'><label>Negatief (onder dit: gebied_negatief)</label>";
  html += "<input name='grens_negatief' type='number' step='0.1' value='" + String(config.grens_negatief, 1) + "'></div>";
  html += "<div class='rij'><label>Laag (t/m dit: gebied_laag)</label>";
  html += "<input name='grens_laag' type='number' step='0.1' value='" + String(config.grens_laag, 1) + "'></div>";
  html += "<div class='rij'><label>Midden (t/m dit: gebied_midden)</label>";
  html += "<input name='grens_midden' type='number' step='0.1' value='" + String(config.grens_midden, 1) + "'></div>";
  html += "<div class='rij'><label>Hoog (t/m dit: gebied_hoog; erboven zeer_hoog)</label>";
  html += "<input name='grens_hoog' type='number' step='0.1' value='" + String(config.grens_hoog, 1) + "'></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>Prijsopbouw (consumentenprijs in ct/kWh)</legend>";
  html += "<div class='rij'><label>EPEX + btw (automatisch, ×1,21)</label>";
  html += "<input value='automatisch' disabled style='color:#888;background:#f0f0f0;'></div>";
  html += "<div class='rij'><label>Opslag/toeslag provider (incl. btw)</label>";
  html += "<input name='opslag_ct' type='number' step='0.1' value='" + String(config.opslag_ct, 1) + "'></div>";
  html += "<div class='rij'><label>Energiebelasting (incl. btw)</label>";
  html += "<input name='energiebelasting_ct' type='number' step='0.1' value='" + String(config.energiebelasting_ct, 1) + "'></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>Zonnestroom-override</legend>";
  html += "<div class='rij'><label>Grens teruglevering (Watt)</label>";
  html += "<input name='grens_zonnestroom_watt' type='number' step='1' value='" + String((int)config.grens_zonnestroom_watt) + "'></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>MQTT</legend>";
  html += "<div class='rij'><label>Broker</label>";
  html += "<input name='mqtt_broker' value='" + String(config.mqtt_broker) + "'></div>";
  html += "<div class='rij'><label>Poort</label>";
  html += "<input name='mqtt_port' type='number' value='" + String(config.mqtt_port) + "'></div>";
  html += "<div class='rij'><label>Out-topic (eigen prijspublicatie)</label>";
  html += "<input name='mqtt_topic_out' value='" + String(config.mqtt_topic_out) + "'></div>";
  html += "<div class='rij'><label>P1-topic (Domoticz-uitvoer)</label>";
  html += "<input name='mqtt_topic_p1' value='" + String(config.mqtt_topic_p1) + "'></div>";
  html += "</fieldset>";

  html += "<button type='submit'>Opslaan</button>";
  html += "</form>";

  html += "<p style='color:#888;font-size:12px;margin-top:16px;'>";
  html += "Vastrechtkosten en de teruggave energiebelasting blijven buiten beschouwing.</p>";

  html += "</body></html>";
  return html;
}

// ---- Debug page: live status + startup log (normal + optional verbose),
// default tab until everything is ready ----
String htmlDebugPagina() {
  struct tm tijdNu;
  bool heeftTijd = tijdBeschikbaar(tijdNu);

  String html = htmlHeaderEnNav("debug", "debug");

  html += "<div class='status'>";
  html += "IP-adres: " + WiFi.localIP().toString() + " (" + String(HOSTNAME) + ".local)<br>";
  html += "Tijd gesynchroniseerd (NTP): <b>" + String(heeftTijd ? "JA" : "NEE") + "</b><br>";
  html += "MQTT: <b>" + String(mqttClient.connected() ? "VERBONDEN" : "NIET VERBONDEN") + "</b> (" +
          String(config.mqtt_broker) + ":" + String(config.mqtt_port) + ")<br>";
  html += "P1-data ontvangen: <b>" + String(p1DataOntvangen ? "JA" : "NEE") + "</b>";
  if (p1DataOntvangen) html += " (laatste teruglevering: " + String(terugleveringWatt, 0) + " W)";
  html += "<br>";
  html += "Vrij heap: " + String((unsigned)ESP.getFreeHeap()) + " bytes<br>";
  html += "Uptime: " + String(millis() / 1000) + " s<br>";
  html += "Alles in orde: <b>" + String(allesInOrde() ? "JA" : "NOG NIET") + "</b><br>";
  html += "Opeenvolgende mislukte ophaalpogingen: <b>" + String(opeenvolgendeMislukkingen) + "</b><br>";
  html += "Uitgebreide logging: <b>" + String(uitgebreideLoggingActief ? "AAN" : "UIT") + "</b>";
  html += "</div>";

  html += "<form method='POST' action='/debug/uitgebreide_logging' style='display:inline-block;'>";
  html += "<input type='hidden' name='actie' value='" + String(uitgebreideLoggingActief ? "uit" : "aan") + "'>";
  html += "<button type='submit'>Uitgebreide logging " + String(uitgebreideLoggingActief ? "uitzetten" : "aanzetten") + "</button>";
  html += "</form>";

  html += "<p style='font-weight:bold;margin-top:14px;'>Opstartlog (vanaf WiFi-verbinding):</p>";
  html += "<pre style='background:#222;color:#0f0;padding:10px;border-radius:6px;font-size:12px;";
  html += "overflow-x:auto;white-space:pre-wrap;'>" + debugLog + "</pre>";

  if (uitgebreideLoggingActief || debugLogUitgebreid.length() > 0) {
    html += "<p style='font-weight:bold;margin-top:14px;'>Uitgebreide log (HTTP-statusregel, headers, heap):</p>";
    html += "<pre style='background:#222;color:#0af;padding:10px;border-radius:6px;font-size:12px;";
    html += "overflow-x:auto;white-space:pre-wrap;'>" + debugLogUitgebreid + "</pre>";
  }

  html += "<form method='POST' action='/debug/herstart' onsubmit=\"return confirm('ESP nu herstarten?');\">";
  html += "<button type='submit' style='background:#e53935;color:#fff;border:none;'>Herstart ESP</button>";
  html += "</form>";

  html += "<p style='color:#888;font-size:12px;'>Deze pagina is de standaard-startpagina totdat ";
  html += "tijd, MQTT en P1-data allemaal in orde zijn — daarna is dat de Grafiek-pagina.</p>";

  html += "</body></html>";
  return html;
}

void handleRoot() {
  if (allesInOrde()) {
    webServer.send(200, "text/html", htmlGrafiekPagina());
  } else {
    webServer.send(200, "text/html", htmlDebugPagina());
  }
}

void handleGrafiek() {
  webServer.send(200, "text/html", htmlGrafiekPagina());
}

void handleUitleg() {
  webServer.send(200, "text/html", htmlUitlegPagina());
}

void handleDebug() {
  webServer.send(200, "text/html", htmlDebugPagina());
}

void handleDebugHerstart() {
  webServer.send(200, "text/html",
    "<html><body><p>ESP herstart nu...</p></body></html>");
  delay(500);  // gives the response a chance to be sent before the restart
  ESP.restart();
}

// Manual on/off switch for verbose logging (see also the automatic escalation
// in prijzenBijwerken()). Not persisted across a reboot — deliberately
// simple, a reboot is a fresh diagnostic session anyway.
void handleDebugUitgebreideLogging() {
  if (webServer.hasArg("actie")) {
    uitgebreideLoggingActief = (webServer.arg("actie") == "aan");
    debugLogVoeg(uitgebreideLoggingActief ? "Uitgebreide logging handmatig aangezet."
                                            : "Uitgebreide logging handmatig uitgezet.");
  }
  webServer.sendHeader("Location", "/debug");
  webServer.send(303);
}

void handleInstellingenPagina() {
  webServer.send(200, "text/html", htmlInstellingenPagina());
}

void handleInstellingenOpslaan() {
  if (webServer.hasArg("grens_negatief")) config.grens_negatief = webServer.arg("grens_negatief").toFloat();
  if (webServer.hasArg("grens_laag"))     config.grens_laag     = webServer.arg("grens_laag").toFloat();
  if (webServer.hasArg("grens_midden"))   config.grens_midden   = webServer.arg("grens_midden").toFloat();
  if (webServer.hasArg("grens_hoog"))     config.grens_hoog     = webServer.arg("grens_hoog").toFloat();
  if (webServer.hasArg("grens_zonnestroom_watt")) config.grens_zonnestroom_watt = webServer.arg("grens_zonnestroom_watt").toFloat();
  if (webServer.hasArg("opslag_ct"))            config.opslag_ct            = webServer.arg("opslag_ct").toFloat();
  if (webServer.hasArg("energiebelasting_ct"))  config.energiebelasting_ct  = webServer.arg("energiebelasting_ct").toFloat();
  if (webServer.hasArg("mqtt_broker"))    strlcpy(config.mqtt_broker, webServer.arg("mqtt_broker").c_str(), sizeof(config.mqtt_broker));
  if (webServer.hasArg("mqtt_port"))      config.mqtt_port      = webServer.arg("mqtt_port").toInt();
  if (webServer.hasArg("mqtt_topic_out")) strlcpy(config.mqtt_topic_out, webServer.arg("mqtt_topic_out").c_str(), sizeof(config.mqtt_topic_out));
  if (webServer.hasArg("mqtt_topic_p1"))  strlcpy(config.mqtt_topic_p1, webServer.arg("mqtt_topic_p1").c_str(), sizeof(config.mqtt_topic_p1));

  configOpslaan();
  mqttClient.disconnect();  // force reconnect + resubscribe with any new settings

  webServer.sendHeader("Location", "/instellingen");
  webServer.send(303);
}

// ===================== WIFI (with verbose diagnostics) =====================


// Human-readable text for a WiFi status code — saves guessing in the Serial
// Monitor.
const char* wifiStatusTekst(wl_status_t status) {
  switch (status) {
    case WL_IDLE_STATUS:     return "IDLE (nog niet begonnen)";
    case WL_NO_SSID_AVAIL:   return "SSID NIET GEVONDEN";
    case WL_SCAN_COMPLETED:  return "SCAN VOLTOOID";
    case WL_CONNECTED:       return "VERBONDEN";
    case WL_CONNECT_FAILED:  return "VERBINDEN MISLUKT (verkeerd wachtwoord of AP weigert?)";
    case WL_CONNECTION_LOST: return "VERBINDING VERLOREN";
    case WL_DISCONNECTED:    return "NIET VERBONDEN";
    default:                 return "ONBEKENDE STATUS";
  }
}

// Connects with verbose logging and accounts for a few known ESP8266
// quirks encountered during this project:
//  - setSleepMode(WIFI_NONE_SLEEP) / persistent(false): already present, see below.
//  - Lower transmit power (setOutputPower): on marginal power supplies (a
//    cheap USB cable/adapter) the current spike while transmitting can cause
//    a brief brownout, making connecting unreliable in a board-dependent way
//    — a known ESP8266 quirk.
//  - WiFi.scanNetworks() beforehand: shows whether the target network is even
//    visible at all and with what signal strength, instead of guessing blindly.
//  - Bounded attempts with status code + RSSI per step, instead of an endless
//    silent "......" that gives no diagnostic information at all.
bool verbindMetWifi(const char* ssid, const char* wachtwoord) {
  Serial.println("--- WiFi-scan (checkt of het doelnetwerk zichtbaar is) ---");
  int gevonden = WiFi.scanNetworks();
  bool netwerkZichtbaar = false;
  for (int i = 0; i < gevonden; i++) {
    Serial.printf("  '%s'  RSSI=%d dBm  kanaal=%d%s\n",
                  WiFi.SSID(i).c_str(), WiFi.RSSI(i), WiFi.channel(i),
                  WiFi.SSID(i) == ssid ? "   <-- doelnetwerk" : "");
    if (WiFi.SSID(i) == ssid) netwerkZichtbaar = true;
  }
  if (!netwerkZichtbaar) {
    Serial.println("WAARSCHUWING: doelnetwerk niet gezien in de scan! (kan alsnog lukken "
                    "als de router 'hidden SSID' gebruikt, maar dat is dan wel de eerste "
                    "verdachte)");
  }

  WiFi.disconnect(true);
  delay(100);
  WiFi.setOutputPower(17.0);  // slightly below the ESP8266 maximum (~20.5 dBm) —
                                // reduces the current spike while transmitting,
                                // against brownouts on marginal power supplies.
                                // Can go lower still (e.g. 15.0) if this isn't enough.

  const int MAX_POGINGEN = 5;
  for (int poging = 1; poging <= MAX_POGINGEN; poging++) {
    Serial.printf("Verbindpoging %d/%d...\n", poging, MAX_POGINGEN);
    WiFi.begin(ssid, wachtwoord);

    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
      delay(500);
      Serial.printf("  status=%s (code %d), RSSI=%d dBm, vrij heap=%u bytes\n",
                     wifiStatusTekst(WiFi.status()), (int)WiFi.status(),
                     WiFi.RSSI(), (unsigned)ESP.getFreeHeap());
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.println("Verbonden!");
      return true;
    }

    Serial.println("  Poging mislukt — korte pauze en opnieuw...");
    WiFi.disconnect(true);
    delay(2000);
  }
  return false;
}

// ===================== SETUP / LOOP =====================

void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.println("esp-price-led v3 — start");

  pinMode(PIN_ROOD, OUTPUT);
  pinMode(PIN_GROEN, OUTPUT);
  digitalWrite(PIN_ROOD, LOW);
  digitalWrite(PIN_GROEN, LOW);

  if (!LittleFS.begin()) {
    Serial.println("LittleFS mount mislukt — formatteren...");
    LittleFS.format();
    LittleFS.begin();
  }
  configLaden();

  for (int i = 0; i < KWARTIEREN_PER_DAG; i++) {
    prijzenVandaag[i] = NAN;
    prijzenMorgen[i] = NAN;
  }

  // ---- WiFi: hardcoded credentials, like the old, always-working ESP_LED
  // sketch. Deliberate choice after extensive testing: WiFiManager's
  // captive-portal provisioning proved unreliable on this ESP8266 (see
  // project history), a plain WiFi.begin() always worked flawlessly here.
  // The credentials themselves are NOT here, but in include/secrets.h (see
  // WIFI_SSID/WIFI_WACHTWOORD there) — that file is in .gitignore and is
  // therefore never committed to GitHub. On a fresh checkout, copy
  // secrets.h.example to secrets.h and fill in your own credentials.

  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);  // prevents packet loss/connect failures from modem sleep
  WiFi.persistent(false);               // no flash wear, always a fresh WiFi.begin()
  WiFi.hostname(HOSTNAME);
  delay(100);  // gives the radio a moment after the mode switch, known ESP8266 recommendation

  if (!verbindMetWifi(WIFI_SSID, WIFI_WACHTWOORD)) {
    Serial.println("WiFi verbinden na meerdere pogingen mislukt — herstart over 10s");
    delay(10000);
    ESP.restart();
  }
  Serial.print("WiFi verbonden, IP: ");
  Serial.println(WiFi.localIP());
  debugLogVoeg("WiFi verbonden, IP=" + WiFi.localIP().toString());

  // ---- mDNS: esp-led.local ----
  if (MDNS.begin(HOSTNAME)) {
    Serial.println("mDNS actief: " HOSTNAME ".local");
    MDNS.addService("http", "tcp", 80);
    debugLogVoeg("mDNS actief: " HOSTNAME ".local");
  } else {
    Serial.println("mDNS starten mislukt (niet kritiek)");
    debugLogVoeg("mDNS starten mislukt (niet kritiek)");
  }

  tijdInstellen();
  debugLogVoeg("NTP-sync gestart (configTzTime aangeroepen)");

  mqttClient.setCallback(mqttBericht);

  webServer.on("/", HTTP_GET, handleRoot);
  webServer.on("/grafiek", HTTP_GET, handleGrafiek);
  webServer.on("/uitleg", HTTP_GET, handleUitleg);
  webServer.on("/instellingen", HTTP_GET, handleInstellingenPagina);
  webServer.on("/instellingen", HTTP_POST, handleInstellingenOpslaan);
  webServer.on("/debug", HTTP_GET, handleDebug);
  webServer.on("/debug/herstart", HTTP_POST, handleDebugHerstart);
  webServer.on("/debug/uitgebreide_logging", HTTP_POST, handleDebugUitgebreideLogging);
  webServer.begin();
  Serial.println("Webserver gestart");
  debugLogVoeg("Webserver gestart op poort 80");
}

void loop() {
  webServer.handleClient();
#ifdef ESP8266
  MDNS.update();  // only needed on ESP8266; ESP32's ESPmDNS is event-based
#endif
  mqttVerbinden();
  mqttClient.loop();

  if (millis() - laatsteFetchPoging > FETCH_INTERVAL_MS || laatsteFetchPoging == 0) {
    struct tm tijdCheck;
    if (tijdBeschikbaar(tijdCheck)) {
      laatsteFetchPoging = millis();
      prijzenBijwerken();
    }
    // Otherwise: time not yet synced — do NOT reset the timer, so the next
    // loop cycle (~50ms later) retries immediately instead of waiting 15 minutes.
  }

  ledsBijwerken();
  mqttPublicerenIndienNodig();

  delay(50);
}
