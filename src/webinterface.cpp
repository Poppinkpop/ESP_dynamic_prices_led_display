#include "webinterface.h"
#include "pinout.h"
#include "config.h"
#include "time_utils.h"
#include "prices.h"
#include "led_logic.h"
#include "mqtt_module.h"
#include "debug_log.h"

WebServerType webServer(80);

// Cheapest-block chart highlight: a subtle, distinct shade of green so it
// doesn't read as one of the zone-color greens (#66bb6a/#00c853) used by
// the bars themselves.
static const char* CHEAPEST_BLOCK_COLOR = "#4db6ac";

// Tiny inline translation helper — returns the Dutch or English string
// depending on config.ui_language. Deliberately simple (no string table):
// this project has a handful of pages, not a large app, so an inline t()
// call at each label is easier to read and maintain than an indirection
// layer. See CLAUDE.md for why this was chosen over a bigger i18n library.
static bool isEnglish() { return config.ui_language[0] == 'e'; }
static String t(const __FlashStringHelper* nl, const __FlashStringHelper* en) { return isEnglish() ? String(en) : String(nl); }

// Determines whether all startup dependencies are ready. Until they are, "/"
// shows the Debug page instead of the chart — see handleRoot().
static bool allSystemsReady() {
  struct tm now;
  return timeAvailable(now) && mqttClient.connected() && p1DataReceived;
}

// Shared <head> + navigation (4 tabs), to avoid duplicating this across pages.
static String htmlHeaderAndNav(const String& title, const String& activePage) {
  String html = F("<!DOCTYPE html><html><head><meta charset='UTF-8'>");
  html += F("<meta name='viewport' content='width=device-width,initial-scale=1'>");
  html += F("<title>esp-price-led — ") + title + F("</title>");
  html += F("<style>body{font-family:Arial;max-width:520px;margin:16px auto;padding:0 12px;font-size:15px;}");
  html += F("h2{margin:0 0 8px 0;}");
  html += F("label{display:block;margin-top:10px;font-weight:bold;}");
  html += F("input,select{width:100%;padding:5px;box-sizing:border-box;}");
  html += F("button{margin-top:14px;padding:8px 18px;}");
  html += F(".status{background:#f4f4f4;padding:10px;border-radius:6px;margin-bottom:12px;font-size:14px;}");
  html += F("nav{margin-bottom:12px;border-bottom:1px solid #ddd;padding-bottom:8px;}");
  html += F("nav a{margin-right:14px;text-decoration:none;color:#1565c0;font-weight:bold;font-size:14px;}");
  html += F("nav a.active{color:#000;text-decoration:underline;}");
  html += F(".row{display:flex;align-items:center;justify-content:space-between;margin-top:6px;gap:8px;}");
  html += F(".row label{flex:1;font-weight:normal;margin:0;font-size:14px;display:flex;align-items:center;}");
  html += F(".row input,.row select{flex:0 0 150px;width:150px;margin:0;padding:5px;}");
  html += F("fieldset{margin-top:14px;border:1px solid #ddd;border-radius:6px;}");
  html += F("legend{font-weight:bold;padding:0 6px;}");
  html += F(".swatch{display:inline-block;width:12px;height:12px;border-radius:3px;margin-right:6px;flex:none;}");
  html += F(".tooltip{position:fixed;display:none;background:#222;color:#fff;padding:4px 8px;border-radius:4px;font-size:12px;pointer-events:none;z-index:10;white-space:nowrap;}");
  html += F("</style></head><body>");
  html += F("<h2>esp-price-led</h2>");
  html += F("<nav>");
  html += F("<a href='/'")         + String(activePage == F("chart")    ? F(" class='active'") : F("")) + F(">") + t(F("Grafiek"), F("Chart")) + F("</a>");
  html += F("<a href='/about'")    + String(activePage == F("about")    ? F(" class='active'") : F("")) + F(">") + t(F("Uitleg"), F("About")) + F("</a>");
  html += F("<a href='/settings'") + String(activePage == F("settings") ? F(" class='active'") : F("")) + F(">") + t(F("Instellingen"), F("Settings")) + F("</a>");
  html += F("<a href='/debug'")    + String(activePage == F("debug")    ? F(" class='active'") : F("")) + F(">Debug</a>");
  html += F("</nav>");
  return html;
}

// Formats a quarter-hour index (see QUARTERS_PER_DAY) as "HH:MM".
static String quarterTimeString(int idx) {
  char buf[8];
  snprintf(buf, sizeof(buf), "%02d:%02d", idx / 4, (idx % 4) * 15);
  return String(buf);
}

// "YYYY-MM-DD" -> "DD-MM-YYYY"
static String displayDate(const String &iso) {
  return iso.substring(8, 10) + F("-") + iso.substring(5, 7) + F("-") + iso.substring(0, 4);
}

// Moment of the last successful price fetch, for the Chart and Debug pages.
static String lastFetchString() {
  if (lastFetchSuccess == 0) return t(F("nog niet"), F("not yet"));
  struct tm tmFetch;
  localtime_r(&lastFetchSuccess, &tmFetch);
  char buf[20];
  strftime(buf, sizeof(buf), "%d-%m-%Y %H:%M", &tmFetch);
  return String(buf);
}

// Finds the cheapest contiguous block of config.cheapest_hours_count hours
// (by consumer price, summed over its quarters) within today's prices.
// Returns the block's start quarter-index, or -1 if the feature is off
// (count == 0) or there's no window with a fully valid (non-NaN) price for
// every quarter — e.g. before today's prices have loaded.
static int cheapestBlockStart() {
  int windowQuarters = config.cheapest_hours_count * 4;
  if (windowQuarters <= 0 || windowQuarters > QUARTERS_PER_DAY) return -1;

  float bestSum = NAN;
  int bestStart = -1;
  for (int start = 0; start <= QUARTERS_PER_DAY - windowQuarters; start++) {
    float sum = 0;
    bool valid = true;
    for (int i = start; i < start + windowQuarters; i++) {
      if (isnan(pricesToday[i])) { valid = false; break; }
      sum += consumerPriceCt(pricesToday[i]);
    }
    if (!valid) continue;
    if (isnan(bestSum) || sum < bestSum) { bestSum = sum; bestStart = start; }
  }
  return bestStart;
}

// ---- Chart page (default tab): the chart itself + a short caption, day/date
// and an hour axis (0/6/12/24) — no external library, simple canvas drawing ----
static String htmlChartPage() {
  struct tm now;
  bool haveTime = timeAvailable(now);
  // Prices of an earlier day (fetching failed): show them, but without "now",
  // the current-quarter marker and the cheapest block, which would be wrong.
  bool pricesCurrent = haveTime && pricesAreForToday(now);

  String html = htmlHeaderAndNav(t(F("grafiek"), F("chart")), F("chart"));
  // Periodic reload keeps the current-quarter marker accurate on a screen
  // that's always visible (e.g. a wall-mounted display) — visibilitychange
  // alone never fires there, so the page would otherwise freeze on whatever
  // quarter it happened to load on.
  html += F("<script>setInterval(function(){location.reload();},30000);");
  html += F("document.addEventListener('visibilitychange',function(){if(!document.hidden){location.reload();}});</script>");
  static const __FlashStringHelper* dayNamesNl[] = {F("zondag"),F("maandag"),F("dinsdag"),F("woensdag"),F("donderdag"),F("vrijdag"),F("zaterdag")};
  static const __FlashStringHelper* dayNamesEn[] = {F("Sunday"),F("Monday"),F("Tuesday"),F("Wednesday"),F("Thursday"),F("Friday"),F("Saturday")};
  if (haveTime) {
    char dateBuf[16];
    char timeBuf[8];
    snprintf(dateBuf, sizeof(dateBuf), "%02d-%02d-%04d", now.tm_mday, now.tm_mon + 1, now.tm_year + 1900);
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", now.tm_hour, now.tm_min);
    const __FlashStringHelper* dayName = isEnglish() ? dayNamesEn[now.tm_wday] : dayNamesNl[now.tm_wday];
    html += F("<p style='font-weight:bold;margin:0 0 8px 0;'>") + String(dayName) + F(" ") + String(dateBuf) + F(", ") + String(timeBuf) + F("</p>");
  }

  if (!pricesCurrent && currentDate.length() == 10) {
    html += F("<p style='color:#e53935;font-weight:bold;margin:0 0 8px 0;'>") +
            t(F("Geen prijzen van vandaag. Dit zijn de laatst ontvangen prijzen, van "),
              F("No prices for today. These are the last received prices, from ")) + displayDate(currentDate) + F(".</p>");
  }
  html += F("<p style='color:#888;font-size:12px;margin:0 0 8px 0;'>") + t(F("Prijzen laatst opgehaald: "), F("Prices last fetched: ")) + lastFetchString() + F("</p>");

  html += F("<div id='tipTop' class='tooltip'></div><div id='tipBottom' class='tooltip'></div>");

  html += F("<p style='font-weight:bold;margin:0 0 4px 0;'>") + t(F("Consumentenprijs (incl. btw)"), F("Consumer price (incl. VAT)")) + F("</p>");

  // Min/max/current consumer price for today, as a simple text line.
  {
    float minCt = NAN, maxCt = NAN, currentCt = NAN;
    for (int i = 0; i < QUARTERS_PER_DAY; i++) {
      if (isnan(pricesToday[i])) continue;
      float ct = consumerPriceCt(pricesToday[i]);
      if (isnan(minCt) || ct < minCt) minCt = ct;
      if (isnan(maxCt) || ct > maxCt) maxCt = ct;
    }
    if (pricesCurrent && !isnan(pricesToday[quarterIndex(now)])) {
      currentCt = consumerPriceCt(pricesToday[quarterIndex(now)]);
    }
    if (!isnan(minCt)) {
      html += F("<p style='font-size:14px;margin:0 0 8px 0;'>");
      if (!isnan(currentCt)) html += t(F("Nu: "), F("Now: ")) + F("<b>") + String(currentCt, 1) + F(" ct/kWh</b> &nbsp;·&nbsp; ");
      html += t(F("Laagste: "), F("Lowest: ")) + String(minCt, 1) + F(" ct/kWh &nbsp;·&nbsp; ") + t(F("Hoogste: "), F("Highest: ")) + String(maxCt, 1) + F(" ct/kWh");
      html += F("</p>");
    }
  }

  int cheapestStart = pricesCurrent ? cheapestBlockStart() : -1;
  int cheapestWindowQuarters = config.cheapest_hours_count * 4;
  if (cheapestStart >= 0) {
    html += F("<p style='font-size:14px;margin:0 0 8px 0;'>") + t(F("Goedkoopste blok: "), F("Cheapest block: ")) +
            F("<span class='swatch' style='background:") + CHEAPEST_BLOCK_COLOR + F(";vertical-align:middle;'></span>") +
            F("<b>") + quarterTimeString(cheapestStart) + F("–") + quarterTimeString(cheapestStart + cheapestWindowQuarters) + F("</b></p>");
  }

  html += F("<canvas id='chart' width='480' height='200' style='width:100%;background:#fafafa;border-radius:6px;'></canvas>");
  html += F("<div style='display:flex;justify-content:space-between;color:#888;font-size:12px;padding:0 2px;'>");
  html += F("<span>0</span><span>3</span><span>6</span><span>9</span><span>12</span><span>15</span><span>18</span><span>21</span><span>24</span></div>");

  html += F("<script>");
  html += F("const quarters=[");
  for (int i = 0; i < QUARTERS_PER_DAY; i++) {
    if (!isnan(pricesToday[i])) {
      float ct = consumerPriceCt(pricesToday[i]);
      float epexCt = pricesToday[i] * 100.0f * (1.0f + config.vat_percent / 100.0f);  // raw exchange price incl. VAT, excl. surcharge/tax
      float epexExVatCt = pricesToday[i] * 100.0f;  // raw exchange price excl. VAT — voor de tweede grafiek
      Zone z = determineZone(pricesToday[i]);
      html += F("[") + String(ct, 2) + F(",'") + String(zoneColor(z)) + F("',") + String(epexCt, 2) + F(",") + String(epexExVatCt, 2) + F("],");
    } else {
      html += F("null,");
    }
  }
  html += F("];");
  html += F("const currentQuarter=") + String(pricesCurrent ? quarterIndex(now) : -1) + F(";");
  html += F("const cheapestStart=") + String(cheapestStart) + F(";const cheapestQuarters=") + String(cheapestWindowQuarters) + F(";");
  html += F("const c=document.getElementById('chart');const ctx=c.getContext('2d');");
  html += F("const valid=quarters.filter(k=>k!==null);");
  html += F("if(valid.length>0){");
  html += F("const prices=valid.map(k=>k[0]);");
  html += F("const min=Math.min(...prices,0);const max=Math.max(...prices);");
  // Bar opacity reflects the raw exchange price (incl. VAT) within today's range:
  // darker/more intense = relatively higher exchange price, lighter = relatively lower.
  // Zone color (hue) still shows the consumer-price zone; this adds a second dimension
  // without a second chart.
  html += F("const barWidth=c.width/quarters.length;");
  // Cheapest-block highlight: a subtle green band behind the bars, spanning
  // the full canvas height, drawn once before the bars so it only shows
  // through the gap above each bar (bars themselves are opaque). Distinct
  // from the black current-quarter outline so the two markings don't clash.
  html += F("if(cheapestStart>=0){ctx.fillStyle='") + String(CHEAPEST_BLOCK_COLOR) + F("';ctx.globalAlpha=0.18;");
  html += F("ctx.fillRect(cheapestStart*barWidth,0,cheapestQuarters*barWidth,c.height);ctx.globalAlpha=1;}");
  // Each bar is split into two stacked segments, proportional to how the
  // consumer price is built up (ct = epexCt + surcharge + tax): the bottom
  // segment (raw exchange price incl. VAT) drawn fairly intense, the top
  // segment (surcharge + energy tax on top of it) drawn more subtly. Split
  // fraction is computed per bar from its own values, so it's correct
  // regardless of how the bar's total height was scaled against the day's
  // min/max above.
  html += F("quarters.forEach((k,i)=>{if(k===null)return;");
  html += F("const barHeight=(k[0]-min)/(max-min+0.001)*(c.height-20);");
  html += F("const epexFraction=k[0]>0?Math.max(0,Math.min(1,k[2]/k[0])):0;");
  html += F("const epexHeight=barHeight*epexFraction;");
  html += F("const barTop=c.height-barHeight;");
  html += F("ctx.fillStyle=k[1];");
  html += F("ctx.globalAlpha=0.80;");
  html += F("ctx.fillRect(i*barWidth,barTop,barWidth-1,barHeight-epexHeight);");
  html += F("ctx.globalAlpha=1.0;");
  html += F("ctx.fillRect(i*barWidth,c.height-epexHeight,barWidth-1,epexHeight);");
  html += F("ctx.globalAlpha=1;");
  html += F("if(i===currentQuarter){ctx.strokeStyle='#000';ctx.lineWidth=2;");
  html += F("ctx.strokeRect(i*barWidth,barTop,barWidth-1,barHeight);}");
  html += F("});");
  html += F("}else{ctx.fillText('") + t(F("Nog geen prijsdata beschikbaar"), F("No price data available yet")) + F("',10,100);}");
  html += F("</script>");

  html += F("<p style='color:#888;font-size:12px;margin-top:8px;'>");
  html += t(F("Consumentenprijs per kwartier, incl. btw. Tik of hover voor de prijs."),
            F("Consumer price per quarter-hour, incl. VAT. Tap or hover for the price."));
  html += F("</p>");

  // ---- Tweede grafiek: alleen EPEX-prijs excl. btw, met zichtbare nullijn
  // (kale beursprijs gaat vaker negatief dan de consumentenprijs, die door
  // toeslag+belasting meestal wordt opgehoogd) ----
  html += F("<p style='font-weight:bold;margin:18px 0 4px 0;'>") + t(F("EPEX-prijs (excl. btw)"), F("EPEX price (excl. VAT)")) + F("</p>");

  // Min/max/current EPEX price excl. VAT for today, zelfde stijl als bovenaan.
  {
    float minExVat = NAN, maxExVat = NAN, currentExVat = NAN;
    for (int i = 0; i < QUARTERS_PER_DAY; i++) {
      if (isnan(pricesToday[i])) continue;
      float exVat = pricesToday[i] * 100.0f;  // raw exchange price excl. VAT, ct/kWh
      if (isnan(minExVat) || exVat < minExVat) minExVat = exVat;
      if (isnan(maxExVat) || exVat > maxExVat) maxExVat = exVat;
    }
    if (pricesCurrent && !isnan(pricesToday[quarterIndex(now)])) {
      currentExVat = pricesToday[quarterIndex(now)] * 100.0f;
    }
    if (!isnan(minExVat)) {
      html += F("<p style='font-size:14px;margin:0 0 8px 0;'>");
      if (!isnan(currentExVat)) html += t(F("Nu: "), F("Now: ")) + F("<b>") + String(currentExVat, 1) + F(" ct/kWh</b> &nbsp;·&nbsp; ");
      html += t(F("Laagste: "), F("Lowest: ")) + String(minExVat, 1) + F(" ct/kWh &nbsp;·&nbsp; ") + t(F("Hoogste: "), F("Highest: ")) + String(maxExVat, 1) + F(" ct/kWh");
      html += F("</p>");
    }
  }

  html += F("<canvas id='chartEpex' width='480' height='120' style='width:100%;background:#fafafa;border-radius:6px;'></canvas>");
  html += F("<div style='display:flex;justify-content:space-between;color:#888;font-size:12px;padding:0 2px;'>");
  html += F("<span>0</span><span>3</span><span>6</span><span>9</span><span>12</span><span>15</span><span>18</span><span>21</span><span>24</span></div>");
  html += F("<script>");
  html += F("const cE=document.getElementById('chartEpex');const ctxE=cE.getContext('2d');");
  html += F("const validE=quarters.filter(k=>k!==null);");
  html += F("if(validE.length>0){");
  html += F("const epexVals=validE.map(k=>k[3]);");
  html += F("const minE=Math.min(...epexVals);const maxE=Math.max(...epexVals);");
  html += F("const rangeE=(maxE-minE)||0.001;");
  html += F("const barWidthE=cE.width/quarters.length;");
  html += F("const zeroY=cE.height-((0-minE)/rangeE)*cE.height;");
  html += F("if(cheapestStart>=0){ctxE.fillStyle='") + String(CHEAPEST_BLOCK_COLOR) + F("';ctxE.globalAlpha=0.18;");
  html += F("ctxE.fillRect(cheapestStart*barWidthE,0,cheapestQuarters*barWidthE,cE.height);ctxE.globalAlpha=1;}");
  html += F("quarters.forEach((k,i)=>{if(k===null)return;");
  html += F("const yVal=cE.height-((k[3]-minE)/rangeE)*cE.height;");
  html += F("const y=Math.min(yVal,zeroY);const h=Math.max(1,Math.abs(zeroY-yVal));");
  html += F("ctxE.fillStyle=k[1];ctxE.globalAlpha=0.80;");
  html += F("ctxE.fillRect(i*barWidthE,y,barWidthE-1,h);ctxE.globalAlpha=1;");
  html += F("if(i===currentQuarter){ctxE.strokeStyle='#000';ctxE.lineWidth=2;");
  html += F("ctxE.strokeRect(i*barWidthE,y,barWidthE-1,h);}");
  html += F("});");
  html += F("ctxE.strokeStyle='#999';ctxE.lineWidth=1;ctxE.beginPath();");
  html += F("ctxE.moveTo(0,zeroY);ctxE.lineTo(cE.width,zeroY);ctxE.stroke();");
  html += F("ctxE.fillStyle='#888';ctxE.font='11px Arial';ctxE.fillText('0',2,zeroY-2);");
  html += F("}else{ctxE.fillText('") + t(F("Nog geen prijsdata beschikbaar"), F("No price data available yet")) + F("',10,60);}");
  html += F("</script>");

  // Hover/tap tooltip for both charts — purely client-side: the browser
  // already has the full 'quarters' array (sent once with the page), so
  // reading a value on hover costs the ESP nothing extra per interaction.
  // Touching/hovering EITHER chart shows both tooltips at that quarter (a
  // linked crosshair), each pinned near the TOP of its OWN chart — not at
  // the cursor/finger position — so a touch tooltip is never hidden under
  // the finger that triggered it. 'field' picks which value from a
  // quarters[] entry to show: 0 = consumer price (top chart), 3 = raw EPEX
  // price excl. VAT (bottom chart).
  html += F("<script>");
  html += F("const tipTop=document.getElementById('tipTop');const tipBottom=document.getElementById('tipBottom');");
  html += F("function quarterAt(canvas,clientX){");
  html += F("const r=canvas.getBoundingClientRect();const bw=canvas.width/quarters.length;");
  html += F("const x=(clientX-r.left)*(canvas.width/r.width);");
  html += F("return Math.max(0,Math.min(quarters.length-1,Math.floor(x/bw)));}");
  html += F("function placeTip(tip,canvas,i,field){");
  html += F("const k=quarters[i];if(!k){tip.style.display='none';return;}");
  html += F("const hh=String(Math.floor(i/4)).padStart(2,'0');const mm=String((i%4)*15).padStart(2,'0');");
  html += F("tip.textContent=hh+':'+mm+'  '+k[field].toFixed(1)+' ct/kWh';");
  html += F("tip.style.display='block';");
  html += F("const r=canvas.getBoundingClientRect();const bw=canvas.width/quarters.length;");
  html += F("const xCenter=r.left+(i+0.5)*bw*(r.width/canvas.width);");
  html += F("let left=xCenter-tip.offsetWidth/2;");
  html += F("left=Math.max(4,Math.min(left,window.innerWidth-tip.offsetWidth-4));");
  html += F("tip.style.left=left+'px';tip.style.top=(r.top+6)+'px';}");
  html += F("function showBoth(canvas,clientX){const i=quarterAt(canvas,clientX);");
  html += F("placeTip(tipTop,c,i,0);placeTip(tipBottom,cE,i,3);}");
  html += F("function hideBoth(){tipTop.style.display='none';tipBottom.style.display='none';}");
  html += F("[c,cE].forEach(function(canvas){");
  html += F("canvas.addEventListener('mousemove',function(e){showBoth(canvas,e.clientX);});");
  html += F("canvas.addEventListener('mouseleave',hideBoth);");
  html += F("canvas.addEventListener('touchstart',function(e){showBoth(canvas,e.touches[0].clientX);e.preventDefault();},{passive:false});");
  html += F("canvas.addEventListener('touchmove',function(e){showBoth(canvas,e.touches[0].clientX);e.preventDefault();},{passive:false});");
  html += F("canvas.addEventListener('touchend',hideBoth);");
  html += F("});");
  html += F("</script>");

  html += F("<p style='color:#888;font-size:12px;margin-top:8px;'>") + t(
    F("Kale beursprijs excl. btw, per kwartier."),
    F("Raw exchange price excl. VAT, per quarter-hour.")
  ) + F("</p>");

  html += F("</body></html>");
  return html;
}

// ---- About page: condensed — how the LEDs/zones work, plus links to the
// full README and PHILOSOPHY docs on GitHub for background reading ----
static String htmlAboutPage() {
  String html = htmlHeaderAndNav(t(F("uitleg"), F("about")), F("about"));

  html += F("<p><b>") + t(F("LED-indicatie voor dynamische stroomprijzen"), F("LED indicator for dynamic electricity prices")) + F("</b></p>");
  html += F("<p>") + t(
    F("De software stuurt een rode en een groene LED aan op een klein kastje met een ESP8266 "
    "of ESP32. De leds geven in één oogopslag aan of het op dat moment gunstig is om "
    "elektriciteit te gebruiken bij een dynamisch energiecontract."),
    F("This firmware drives a red and a green LED on a small box with an ESP8266 or ESP32. "
    "The LEDs show at a glance whether it's currently a good moment to use electricity on a "
    "dynamic energy contract.")
  ) + F("</p>");

  html += F("<p><b>") + t(F("Betekenis van de LED's"), F("What the LEDs mean")) + F("</b></p><ul>");
  html += F("<li>") + t(F("Groen: gunstig moment; gebruik gerust stroom."), F("Green: favorable moment; feel free to use electricity.")) + F("</li>");
  html += F("<li>") + t(F("Rood: ongunstig moment; stel groot verbruik liever uit."), F("Red: unfavorable moment; better to postpone heavy usage.")) + F("</li>");
  html += F("<li>") + t(F("Groen en rood tegelijk: geen duidelijk voor- of nadeel; gebruik stroom zoals gewoonlijk."), F("Green and red together: no clear advantage or disadvantage; use electricity as usual.")) + F("</li>");
  html += F("<li>") + t(F("Knipperend groen: extra voordelig moment (zeer lage of negatieve prijs)."), F("Blinking green: an extra favorable moment (very low or negative price).")) + F("</li>");
  html += F("<li>") + t(F("Knipperend rood: het duurste moment van de dag; verbruik bij voorkeur uitstellen."), F("Blinking red: the most expensive moment of the day; postpone usage if possible.")) + F("</li>");
  html += F("<li>") + t(F("Groen en rood knipperen samen: storing, er zijn geen prijzen van vandaag. De grafiek toont de laatst ontvangen prijzen."), F("Green and red blinking together: fault, there are no prices for today. The chart shows the last received prices.")) + F("</li>");
  html += F("</ul>");

  html += F("<p><b>") + t(F("Instelbare prijsgebieden"), F("Configurable price zones")) + F("</b></p>");
  html += F("<p>") + t(
    F("De vier grenzen (Negatief/Laag/Midden/Hoog) die bepalen wanneer een prijs 'gunstig' of "
    "'ongunstig' is, stel je zelf in op de Instellingen-pagina. De kleuren in de grafiek "
    "volgen dezelfde grenzen als de LED's."),
    F("The four thresholds (Negative/Low/Mid/High) that decide when a price counts as "
    "'favorable' or 'unfavorable' are set on the Settings page. The chart colors follow the "
    "same thresholds as the LEDs.")
  ) + F("</p>");

  html += F("<p><b>") + t(F("Zonnestroom-override"), F("Solar feed-in override")) + F("</b></p>");
  html += F("<p>") + t(
    F("Ook wanneer de stroomprijs normaal 'rood' zou zijn, kan de groene LED toch gaan branden "
    "als je zonnepanelen op dat moment voldoende stroom terugleveren (gemeten via de "
    "P1-meter). Deze override werkt alleen in situaties waarin normaal de rode LED zou "
    "branden; bij groen verandert er niets."),
    F("Even when the price would normally be 'red', the green LED can still light up if your "
    "solar panels are feeding back enough power at that moment (measured via the P1 meter). "
    "This override only applies where the red LED would otherwise be lit; nothing changes "
    "when it's already green.")
  ) + F("</p>");

  html += F("<p><b>") + t(F("Goedkoopste blok in de grafiek"), F("Cheapest block in the chart")) + F("</b></p>");
  html += F("<p>") + t(
    F("Op de Grafiek-pagina wordt het goedkoopste blok van dit aantal uren groen gemarkeerd. "
    "Instelbaar op de Instellingen-pagina (0 = uit). Alleen in de grafiek, geen effect op de LED's."),
    F("On the Chart page, the cheapest block of this many hours is highlighted in green. "
    "Configurable on the Settings page (0 = off). Chart only, no effect on the LEDs.")
  ) + F("</p>");

  html += F("<p><b>") + t(F("Hardware-aansluiting"), F("Hardware wiring")) + F("</b></p>");
  html += F("<p><u>ESP8266</u></p><ul>");
  html += F("<li>") + t(F("Rode LED: D6 (GPIO12)"), F("Red LED: D6 (GPIO12)")) + F("</li>");
  html += F("<li>") + t(F("Groene LED: D7 (GPIO13)"), F("Green LED: D7 (GPIO13)")) + F("</li>");
  html += F("</ul>");
  html += F("<p><u>ESP32</u></p><ul>");
  html += F("<li>") + t(F("Rode LED: GPIO25"), F("Red LED: GPIO25")) + F("</li>");
  html += F("<li>") + t(F("Groene LED: GPIO26"), F("Green LED: GPIO26")) + F("</li>");
  html += F("</ul>");

  html += F("<p><b>") + t(F("Meer lezen"), F("Further reading")) + F("</b></p>");
  html += F("<p>") + t(F("Volledige achtergrond en filosofie van dit project:"), F("Full background and philosophy of this project:")) + F("</p>");
  html += F("<ul>");
  html += F("<li><a href='https://github.com/Poppinkpop/ESP_dynamic_prices_led_display/blob/main/README.md' target='_blank'>README.md</a></li>");
  html += F("<li><a href='https://github.com/Poppinkpop/ESP_dynamic_prices_led_display/blob/main/PHILOSOPHY.md' target='_blank'>PHILOSOPHY.md</a></li>");
  html += F("</ul>");

  html += F("</body></html>");
  return html;
}

// ---- Settings page: compact (mobile-friendly), includes price breakdown,
// zone-color legend, and the EPEX bidding zone chooser (shown in both NL
// and EN — see CLAUDE.md, one shared config field regardless of UI language) ----
static String htmlSettingsPage() {
  String html = htmlHeaderAndNav(t(F("instellingen"), F("settings")), F("settings"));

  html += F("<form method='POST' action='/settings'>");

  html += F("<fieldset><legend>") + t(F("Taal / Language"), F("Language / Taal")) + F("</legend>");
  html += F("<div class='row'><label>") + t(F("Taal"), F("Language")) + F("</label>");
  html += F("<select name='ui_language' onchange='this.form.submit()'>");
  html += String(F("<option value='nl'")) + (!isEnglish() ? F(" selected") : F("")) + F(">Nederlands</option>");
  html += String(F("<option value='en'")) + (isEnglish() ? F(" selected") : F("")) + F(">English</option>");
  html += F("</select></div>");
  html += F("</fieldset>");

  html += F("<fieldset><legend>") + t(F("Prijsgebieden (ct/kWh, consumentenprijs)"), F("Price zones (ct/kWh, consumer price)")) + F("</legend>");
  html += F("<p style='font-size:13px;color:#555;margin:4px 0 8px 0;'>") + t(
    F("Kleurcode: Negatief en Laag = groen &middot; Midden = oranje &middot; Hoog en Zeer hoog = rood."),
    F("Color code: Negative and Low = green &middot; Mid = orange &middot; High and Very high = red.")
  ) + F("</p>");
  html += F("<div class='row'><label><span class='swatch' style='background:") + String(zoneColor(ZONE_NEGATIVE)) + F("'></span>") +
          t(F("Negatief (onder dit)"), F("Negative (below this)")) + F("</label>");
  html += F("<input name='threshold_negative' type='number' step='0.1' value='") + String(config.threshold_negative, 1) + F("'></div>");
  html += F("<div class='row'><label><span class='swatch' style='background:") + String(zoneColor(ZONE_LOW)) + F("'></span>") +
          t(F("Laag (t/m dit)"), F("Low (up to this)")) + F("</label>");
  html += F("<input name='threshold_low' type='number' step='0.1' value='") + String(config.threshold_low, 1) + F("'></div>");
  html += F("<div class='row'><label><span class='swatch' style='background:") + String(zoneColor(ZONE_MID)) + F("'></span>") +
          t(F("Midden (t/m dit)"), F("Mid (up to this)")) + F("</label>");
  html += F("<input name='threshold_mid' type='number' step='0.1' value='") + String(config.threshold_mid, 1) + F("'></div>");
  html += F("<div class='row'><label><span class='swatch' style='background:") + String(zoneColor(ZONE_HIGH)) + F("'></span>") +
          t(F("Hoog (t/m dit; erboven Zeer hoog)"), F("High (up to this; above is Very high)")) + F("</label>");
  html += F("<input name='threshold_high' type='number' step='0.1' value='") + String(config.threshold_high, 1) + F("'></div>");
  html += F("</fieldset>");

  html += F("<fieldset><legend>") + t(F("Prijsopbouw (consumentenprijs in ct/kWh)"), F("Price breakdown (consumer price in ct/kWh)")) + F("</legend>");
  if (!isEnglish()) {
    html += F("<p style='font-size:13px;color:#555;margin:4px 0 8px 0;'>Standaardwaarden zijn Nederlandse 2025-tarieven "
            "(21% btw, energiebelasting incl. btw). Pas aan naar jouw eigen contract/land.</p>");
  } else {
    html += F("<p style='font-size:13px;color:#555;margin:4px 0 8px 0;'>Defaults ship with Dutch 2025 rates "
            "(21% VAT, energy tax incl. VAT). Adjust these to match your own contract/country.</p>");
  }
  html += F("<div class='row'><label>") + t(F("EPEX-prijs + btw (automatisch)"), F("Exchange price + VAT (automatic)")) + F("</label>");
  html += F("<input value='") + t(F("automatisch"), F("automatic")) + F("' disabled style='color:#888;background:#f0f0f0;'></div>");
  html += F("<div class='row'><label>") + t(F("Btw-percentage"), F("VAT percentage")) + F("</label>");
  html += F("<input name='vat_percent' type='number' step='0.1' value='") + String(config.vat_percent, 1) + F("'></div>");
  html += F("<div class='row'><label>") + t(F("Leverancierstoeslag (incl. btw)"), F("Supplier surcharge (VAT included)")) + F("</label>");
  html += F("<input name='surcharge_ct' type='number' step='0.1' value='") + String(config.surcharge_ct, 1) + F("'></div>");
  html += F("<div class='row'><label>") + t(F("Energiebelasting (incl. btw)"), F("Energy tax (VAT included)")) + F("</label>");
  html += F("<input name='energy_tax_ct' type='number' step='0.1' value='") + String(config.energy_tax_ct, 1) + F("'></div>");
  html += F("</fieldset>");

  html += F("<fieldset><legend>") + t(F("Zonnestroom-override"), F("Solar feed-in override")) + F("</legend>");
  html += F("<div class='row'><label>") + t(F("Grens teruglevering (Watt)"), F("Feed-in threshold (Watt)")) + F("</label>");
  html += F("<input name='solar_feedin_threshold_watt' type='number' step='1' value='") + String((int)config.solar_feedin_threshold_watt) + F("'></div>");
  html += F("</fieldset>");

  html += F("<fieldset><legend>") + t(F("Grafiek"), F("Chart")) + F("</legend>");
  html += F("<div class='row'><label>") + t(F("Aantal goedkoopste uren tonen"), F("Number of cheapest hours to show")) + F("</label>");
  html += F("<input name='cheapest_hours_count' type='number' min='0' max='23' step='1' value='") + String(config.cheapest_hours_count) + F("'></div>");
  html += F("<p style='font-size:12px;color:#888;margin:4px 0 0 0;'>") + t(
    F("Markeert in de grafiek het aaneengesloten blok van zoveel uur met de laagste gemiddelde prijs van de dag — bijvoorbeeld handig om te zien wanneer de wasmachine het voordeligst kan draaien. Op 0 zetten schakelt de markering uit."),
    F("Highlights the contiguous block of this many hours with the lowest average price of the day in the chart — handy to see, for example, the cheapest time to run the washing machine. Set to 0 to turn the marking off.")
  ) + F("</p>");
  html += F("</fieldset>");

  html += F("<fieldset><legend>") + t(F("Regio"), F("Region")) + F("</legend>");
  {
    // Shown in both NL and EN — it's one shared config.bidding_zone field
    // regardless of which language you set it from (KIS: no per-language
    // duplication). Previously EN-only, which confusingly let a zone change
    // made in English silently affect the Dutch UI too — see CLAUDE.md.
    html += F("<div class='row'><label>") + t(F("EPEX-prijsgebied"), F("EPEX bidding zone")) + F("</label>");
    html += F("<select name='bidding_zone'>");
    struct { const char* code; const __FlashStringHelper* labelNl; const __FlashStringHelper* labelEn; } zones[] = {
      {"NL", F("Nederland (NL)"), F("Netherlands (NL)")},
      {"BE", F("België (BE)"), F("Belgium (BE)")},
      {"DE-LU", F("Duitsland/Luxemburg (DE-LU)"), F("Germany/Luxembourg (DE-LU)")},
      {"FR", F("Frankrijk (FR)"), F("France (FR)")},
      {"AT", F("Oostenrijk (AT)"), F("Austria (AT)")},
      {"DK1", F("Denemarken West (DK1)"), F("Denmark West (DK1)")},
      {"DK2", F("Denemarken Oost (DK2)"), F("Denmark East (DK2)")},
    };
    for (auto &zone : zones) {
      html += String(F("<option value='")) + zone.code + F("'") + (strcmp(config.bidding_zone, zone.code) == 0 ? F(" selected") : F("")) + F(">") + t(zone.labelNl, zone.labelEn) + F("</option>");
    }
    html += F("</select></div>");
    html += F("<p style='font-size:12px;color:#888;margin:4px 0 0 0;'>") + t(
      F("Alleen EPEX-prijsgebieden — zie de energy-charts.info API voor de volledige lijst als jouw gebied er niet bij staat."),
      F("EPEX bidding zones only — see the energy-charts.info API for the full zone list if yours isn't in the dropdown.")
    ) + F("</p>");
  }
  {
    // Named presets instead of a raw POSIX TZ string — much friendlier, and
    // (unlike a fixed +1/+2 offset) still handles the DST switch twice a
    // year automatically. All EPEX zones currently offered above (NL, BE,
    // DE-LU, FR, AT, DK1, DK2) share the same CET/CEST rule, so most users
    // just pick the first option; the others are here for when non-EPEX or
    // future zones are added. "Custom" reveals a raw-string field for edge
    // cases, without needing a firmware update to support a new region.
    struct { const char* value; const __FlashStringHelper* labelNl; const __FlashStringHelper* labelEn; } tzPresets[] = {
      {"CET-1CEST,M3.5.0,M10.5.0/3", F("Midden-Europa (CET/CEST) — Amsterdam, Berlijn, Parijs, Brussel, Wenen, Kopenhagen"), F("Central Europe (CET/CEST) — Amsterdam, Berlin, Paris, Brussels, Vienna, Copenhagen")},
      {"GMT0BST,M3.5.0/1,M10.5.0",   F("West-Europa (GMT/BST) — Londen, Lissabon, Dublin"), F("Western Europe (GMT/BST) — London, Lisbon, Dublin")},
      {"EET-2EEST,M3.5.0/3,M10.5.0/4",F("Oost-Europa (EET/EEST) — Helsinki, Athene, Boekarest"), F("Eastern Europe (EET/EEST) — Helsinki, Athens, Bucharest")},
      {"UTC0", F("UTC (geen zomertijd)"), F("UTC (no daylight saving)")},
    };
    bool matchesPreset = false;
    html += F("<div class='row'><label>") + t(F("Tijdzone"), F("Timezone")) + F("</label>");
    html += F("<select id='tz_preset' onchange=\"document.getElementById('timezone').value=this.value=='custom'?'':this.value;document.getElementById('tz_custom_row').style.display=this.value=='custom'?'flex':'none';\">");
    for (auto &preset : tzPresets) {
      bool selected = strcmp(config.timezone, preset.value) == 0;
      if (selected) matchesPreset = true;
      html += String(F("<option value='")) + preset.value + F("'") + (selected ? F(" selected") : F("")) + F(">") + t(preset.labelNl, preset.labelEn) + F("</option>");
    }
    html += String(F("<option value='custom'")) + (!matchesPreset ? F(" selected") : F("")) + F(">") + t(F("Aangepast (geavanceerd)"), F("Custom (advanced)")) + F("</option>");
    html += F("</select></div>");
    html += F("<div class='row' id='tz_custom_row' style='display:") + String(matchesPreset ? F("none") : F("flex")) + F("'>");
    html += F("<label>") + t(F("Eigen POSIX TZ-string"), F("Custom POSIX TZ string")) + F("</label>");
    html += F("<input id='timezone' name='timezone' value='") + String(config.timezone) + F("'></div>");
  }
  html += F("</fieldset>");

  html += F("<fieldset><legend>MQTT</legend>");
  html += F("<div class='row'><label>") + t(F("Broker"), F("Broker")) + F("</label>");
  html += F("<input name='mqtt_broker' value='") + String(config.mqtt_broker) + F("'></div>");
  html += F("<div class='row'><label>") + t(F("Poort"), F("Port")) + F("</label>");
  html += F("<input name='mqtt_port' type='number' value='") + String(config.mqtt_port) + F("'></div>");
  html += F("<div class='row'><label>") + t(F("P1-topic (Domoticz-uitvoer)"), F("P1 topic (Domoticz output)")) + F("</label>");
  html += F("<input name='mqtt_topic_p1' value='") + String(config.mqtt_topic_p1) + F("'></div>");
  html += F("<p style='font-size:12px;color:#888;margin:4px 0 8px 0;'>") + t(
    F("Dit topic wordt alleen gelezen (invoer voor de zonnestroom-override), niet door de ESP gepubliceerd."),
    F("This topic is only read (input for the solar feed-in override), not published by the ESP.")
  ) + F("</p>");
  html += F("<p style='font-size:13px;font-weight:bold;margin:10px 0 4px 0;'>") + t(F("Wat de ESP zelf publiceert:"), F("What the ESP itself publishes:")) + F("</p>");
  html += F("<p style='font-size:12px;color:#555;margin:0 0 8px 0;'>") + t(
    F("Automatisch en 'retained' (Home Assistant/Domoticz MQTT Discovery — geen instelling nodig):"),
    F("Automatic and retained (Home Assistant/Domoticz MQTT Discovery — no setting needed):")
  ) + F("</p>");
  html += F("<ul style='font-size:12px;color:#555;margin:0 0 8px 0;padding-left:18px;'>");
  html += F("<li><code>esp_led/price/state</code> — ") + t(F("huidige consumentenprijs (ct/kWh)"), F("current consumer price (ct/kWh)")) + F("</li>");
  html += F("<li><code>esp_led/price/zone</code> — ") + t(F("huidig prijsgebied (bijv. zone_low, zone_high)"), F("current price zone (e.g. zone_low, zone_high)")) + F("</li>");
  html += F("</ul>");
  html += F("<p style='font-size:12px;color:#888;margin:0;'>") + t(
    F("Deze twee topics zijn beschikbaar om af te nemen door andere systemen (bijv. Home Assistant of Domoticz) — er is geen apart topic in te stellen."),
    F("These two topics are available for other systems (e.g. Home Assistant or Domoticz) to consume — there is no separate topic to configure.")
  ) + F("</p>");
  html += F("</fieldset>");

  html += F("<button type='submit'>") + t(F("Opslaan"), F("Save")) + F("</button>");
  html += F("</form>");

  html += F("<p style='color:#888;font-size:12px;margin-top:16px;'>") + t(
    F("Vastrechtkosten en de teruggave energiebelasting blijven buiten beschouwing."),
    F("A fixed standing charge and any energy-tax rebate are not included.")
  ) + F("</p>");

  html += F("</body></html>");
  return html;
}

// ---- Debug page: live status + startup log (normal + optional verbose),
// default tab until everything is ready ----
static String htmlDebugPage() {
  struct tm now;
  bool haveTime = timeAvailable(now);

  String html = htmlHeaderAndNav(F("debug"), F("debug"));

  html += F("<div class='status'>");
  html += t(F("IP-adres: "), F("IP address: ")) + WiFi.localIP().toString() + F(" (") + String(HOSTNAME) + F(".local)<br>");
  html += t(F("Tijd gesynchroniseerd (NTP): "), F("Time synchronized (NTP): ")) + F("<b>") + String(haveTime ? t(F("JA"),F("YES")) : t(F("NEE"),F("NO"))) + F("</b><br>");
  html += F("MQTT: <b>") + String(mqttClient.connected() ? t(F("VERBONDEN"),F("CONNECTED")) : t(F("NIET VERBONDEN"),F("NOT CONNECTED"))) + F("</b> (") +
          String(config.mqtt_broker) + F(":") + String(config.mqtt_port) + F(")<br>");
  html += t(F("P1-data ontvangen: "), F("P1 data received: ")) + F("<b>") + String(p1DataReceived ? t(F("JA"),F("YES")) : t(F("NEE"),F("NO"))) + F("</b>");
  if (p1DataReceived) html += t(F(" (laatste teruglevering: "), F(" (last feed-in: ")) + String(feedInWatt, 0) + F(" W)");
  html += F("<br>");
  html += t(F("Vrij heap: "), F("Free heap: ")) + String((unsigned)ESP.getFreeHeap()) + F(" bytes<br>");
  html += t(F("Uptime: "), F("Uptime: ")) + String(millis() / 1000) + F(" s<br>");
  html += t(F("Alles in orde: "), F("All systems ready: ")) + F("<b>") + String(allSystemsReady() ? t(F("JA"),F("YES")) : t(F("NOG NIET"),F("NOT YET"))) + F("</b><br>");
  html += t(F("Prijzen laatst opgehaald: "), F("Prices last fetched: ")) + F("<b>") + lastFetchString() + F("</b><br>");
  html += t(F("Opeenvolgende mislukte ophaalpogingen: "), F("Consecutive failed fetch attempts: ")) + F("<b>") + String(consecutiveFailures) + F("</b><br>");
  html += t(F("Uitgebreide logging: "), F("Verbose logging: ")) + F("<b>") + String(verboseLoggingActive ? t(F("AAN"),F("ON")) : t(F("UIT"),F("OFF"))) + F("</b>");
  html += F("</div>");

  html += F("<form method='POST' action='/debug/verbose_logging' style='display:inline-block;'>");
  html += F("<input type='hidden' name='action' value='") + String(verboseLoggingActive ? F("off") : F("on")) + F("'>");
  html += F("<button type='submit'>") + t(F("Uitgebreide logging "), F("Verbose logging ")) + String(verboseLoggingActive ? t(F("uitzetten"),F("off")) : t(F("aanzetten"),F("on"))) + F("</button>");
  html += F("</form>");

  html += F("<p style='font-weight:bold;margin-top:14px;'>") + t(F("Opstartlog (vanaf WiFi-verbinding):"), F("Startup log (from WiFi connection):")) + F("</p>");
  html += F("<pre style='background:#222;color:#0f0;padding:10px;border-radius:6px;font-size:12px;");
  html += F("overflow-x:auto;white-space:pre-wrap;'>") + debugLog + F("</pre>");

  if (verboseLoggingActive || debugLogVerbose.length() > 0) {
    html += F("<p style='font-weight:bold;margin-top:14px;'>") + t(F("Uitgebreide log (HTTP-statusregel, headers, heap):"), F("Verbose log (HTTP status line, headers, heap):")) + F("</p>");
    html += F("<pre style='background:#222;color:#0af;padding:10px;border-radius:6px;font-size:12px;");
    html += F("overflow-x:auto;white-space:pre-wrap;'>") + debugLogVerbose + F("</pre>");
  }

  html += F("<form method='POST' action='/debug/restart' onsubmit=\"return confirm('") + t(F("ESP nu herstarten?"), F("Restart the ESP now?")) + F("');\">");
  html += F("<button type='submit' style='background:#e53935;color:#fff;border:none;'>") + t(F("Herstart ESP"), F("Restart ESP")) + F("</button>");
  html += F("</form>");

  html += F("<p style='color:#888;font-size:12px;'>") + t(
    F("Deze pagina is de standaard-startpagina totdat tijd, MQTT en P1-data allemaal in orde zijn — daarna is dat de Grafiek-pagina."),
    F("This page is the default start page until time, MQTT and P1 data are all ready — after that it's the Chart page.")
  ) + F("</p>");

  html += F("</body></html>");
  return html;
}

static void handleRoot() {
  if (allSystemsReady()) {
    webServer.send(200, "text/html", htmlChartPage());
  } else {
    webServer.send(200, "text/html", htmlDebugPage());
  }
}

static void handleChart() {
  webServer.send(200, "text/html", htmlChartPage());
}

static void handleAbout() {
  webServer.send(200, "text/html", htmlAboutPage());
}

static void handleDebug() {
  webServer.send(200, "text/html", htmlDebugPage());
}

static void handleDebugRestart() {
  webServer.send(200, "text/html",
    "<html><body><p>" + t(F("ESP herstart nu..."), F("Restarting ESP now...")) + "</p></body></html>");
  delay(500);  // give the response a chance to be sent before restarting
  ESP.restart();
}

// Manual on/off switch for verbose logging (see also the automatic
// escalation in prices.cpp). Not persisted across a restart — deliberately
// simple, a restart is a fresh diagnostic session anyway.
static void handleDebugVerboseLogging() {
  if (webServer.hasArg("action")) {
    verboseLoggingActive = (webServer.arg("action") == "on");
    debugLogAdd(verboseLoggingActive ? "Verbose logging manually turned on."
                                       : "Verbose logging manually turned off.");
  }
  webServer.sendHeader("Location", "/debug");
  webServer.send(303);
}

static void handleSettingsPage() {
  webServer.send(200, "text/html", htmlSettingsPage());
}

static void handleSettingsSave() {
  if (webServer.hasArg("ui_language")) strlcpy(config.ui_language, webServer.arg("ui_language").c_str(), sizeof(config.ui_language));

  if (webServer.hasArg("threshold_negative")) config.threshold_negative = webServer.arg("threshold_negative").toFloat();
  if (webServer.hasArg("threshold_low"))      config.threshold_low      = webServer.arg("threshold_low").toFloat();
  if (webServer.hasArg("threshold_mid"))      config.threshold_mid      = webServer.arg("threshold_mid").toFloat();
  if (webServer.hasArg("threshold_high"))     config.threshold_high     = webServer.arg("threshold_high").toFloat();
  if (webServer.hasArg("solar_feedin_threshold_watt")) config.solar_feedin_threshold_watt = webServer.arg("solar_feedin_threshold_watt").toFloat();
  if (webServer.hasArg("cheapest_hours_count")) {
    int hours = webServer.arg("cheapest_hours_count").toInt();
    config.cheapest_hours_count = (uint8_t)constrain(hours, 0, 23);
  }

  if (webServer.hasArg("vat_percent"))   config.vat_percent   = webServer.arg("vat_percent").toFloat();
  if (webServer.hasArg("surcharge_ct"))  config.surcharge_ct  = webServer.arg("surcharge_ct").toFloat();
  if (webServer.hasArg("energy_tax_ct")) config.energy_tax_ct = webServer.arg("energy_tax_ct").toFloat();

  // Stored prices only become invalid if the zone or timezone really changes.
  bool regionChanged = (webServer.hasArg("bidding_zone") && webServer.arg("bidding_zone") != config.bidding_zone) ||
                       (webServer.hasArg("timezone") && webServer.arg("timezone") != config.timezone);

  // bidding_zone is now shown in both the NL and EN UI (one unified field,
  // no per-language duplication — see CLAUDE.md).
  if (webServer.hasArg("bidding_zone")) strlcpy(config.bidding_zone, webServer.arg("bidding_zone").c_str(), sizeof(config.bidding_zone));
  if (webServer.hasArg("timezone")) {
    strlcpy(config.timezone, webServer.arg("timezone").c_str(), sizeof(config.timezone));
    timeSetup();  // re-apply immediately so a changed timezone takes effect without a restart
  }

  if (webServer.hasArg("mqtt_broker"))    strlcpy(config.mqtt_broker, webServer.arg("mqtt_broker").c_str(), sizeof(config.mqtt_broker));
  if (webServer.hasArg("mqtt_port"))      config.mqtt_port      = webServer.arg("mqtt_port").toInt();
  if (webServer.hasArg("mqtt_topic_p1"))  strlcpy(config.mqtt_topic_p1, webServer.arg("mqtt_topic_p1").c_str(), sizeof(config.mqtt_topic_p1));

  configSave();
  forceRefetchPrices(regionChanged);  // fetch missing prices right away; discard the old ones only if the region changed
  mqttClient.disconnect();   // force reconnect + resubscribe (and re-publish discovery) with any new settings

  webServer.sendHeader("Location", "/settings");
  webServer.send(303);
}

void webinterfaceRegisterRoutes() {
  webServer.on("/", HTTP_GET, handleRoot);
  webServer.on("/chart", HTTP_GET, handleChart);
  webServer.on("/about", HTTP_GET, handleAbout);
  webServer.on("/settings", HTTP_GET, handleSettingsPage);
  webServer.on("/settings", HTTP_POST, handleSettingsSave);
  webServer.on("/debug", HTTP_GET, handleDebug);
  webServer.on("/debug/restart", HTTP_POST, handleDebugRestart);
  webServer.on("/debug/verbose_logging", HTTP_POST, handleDebugVerboseLogging);
  webServer.begin();
  Serial.println("Web server started");
  debugLogAdd("Web server started on port 80");
}
