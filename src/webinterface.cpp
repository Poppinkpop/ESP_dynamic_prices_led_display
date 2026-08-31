#include "webinterface.h"
#include "pinout.h"
#include "config.h"
#include "time_utils.h"
#include "prices.h"
#include "led_logic.h"
#include "mqtt_module.h"
#include "debug_log.h"

WebServerType webServer(80);

// Tiny inline translation helper — returns the Dutch or English string
// depending on config.ui_language. Deliberately simple (no string table):
// this project has a handful of pages, not a large app, so an inline t()
// call at each label is easier to read and maintain than an indirection
// layer. See CLAUDE.md for why this was chosen over a bigger i18n library.
static bool isEnglish() { return config.ui_language[0] == 'e'; }
static String t(const char* nl, const char* en) { return isEnglish() ? String(en) : String(nl); }

// Determines whether all startup dependencies are ready. Until they are, "/"
// shows the Debug page instead of the chart — see handleRoot().
static bool allSystemsReady() {
  struct tm now;
  return timeAvailable(now) && mqttClient.connected() && p1DataReceived;
}

// Shared <head> + navigation (4 tabs), to avoid duplicating this across pages.
static String htmlHeaderAndNav(const String& title, const String& activePage) {
  String html = "<!DOCTYPE html><html><head><meta charset='UTF-8'>";
  html += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
  html += "<title>esp-price-led — " + title + "</title>";
  html += "<style>body{font-family:Arial;max-width:520px;margin:16px auto;padding:0 12px;font-size:15px;}";
  html += "h2{margin:0 0 8px 0;}";
  html += "label{display:block;margin-top:10px;font-weight:bold;}";
  html += "input,select{width:100%;padding:5px;box-sizing:border-box;}";
  html += "button{margin-top:14px;padding:8px 18px;}";
  html += ".status{background:#f4f4f4;padding:10px;border-radius:6px;margin-bottom:12px;font-size:14px;}";
  html += "nav{margin-bottom:12px;border-bottom:1px solid #ddd;padding-bottom:8px;}";
  html += "nav a{margin-right:14px;text-decoration:none;color:#1565c0;font-weight:bold;font-size:14px;}";
  html += "nav a.active{color:#000;text-decoration:underline;}";
  html += ".row{display:flex;align-items:center;justify-content:space-between;margin-top:6px;gap:8px;}";
  html += ".row label{flex:1;font-weight:normal;margin:0;font-size:14px;display:flex;align-items:center;}";
  html += ".row input,.row select{flex:0 0 150px;width:150px;margin:0;padding:5px;}";
  html += "fieldset{margin-top:14px;border:1px solid #ddd;border-radius:6px;}";
  html += "legend{font-weight:bold;padding:0 6px;}";
  html += ".swatch{display:inline-block;width:12px;height:12px;border-radius:3px;margin-right:6px;flex:none;}";
  html += "</style></head><body>";
  html += "<h2>esp-price-led</h2>";
  html += "<nav>";
  html += "<a href='/'"         + String(activePage == "chart"    ? " class='active'" : "") + ">" + t("Grafiek", "Chart") + "</a>";
  html += "<a href='/about'"    + String(activePage == "about"    ? " class='active'" : "") + ">" + t("Uitleg", "About") + "</a>";
  html += "<a href='/settings'" + String(activePage == "settings" ? " class='active'" : "") + ">" + t("Instellingen", "Settings") + "</a>";
  html += "<a href='/debug'"    + String(activePage == "debug"    ? " class='active'" : "") + ">Debug</a>";
  html += "</nav>";
  return html;
}

// ---- Chart page (default tab): the chart itself + a short caption, day/date
// and an hour axis (0/6/12/24) — no external library, simple canvas drawing ----
static String htmlChartPage() {
  struct tm now;
  bool haveTime = timeAvailable(now);

  String html = htmlHeaderAndNav(t("grafiek", "chart"), "chart");
  html += "<script>setTimeout(function(){location.reload();},3000);</script>";

  static const char* dayNamesNl[] = {"zondag","maandag","dinsdag","woensdag","donderdag","vrijdag","zaterdag"};
  static const char* dayNamesEn[] = {"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
  if (haveTime) {
    char dateBuf[16];
    char timeBuf[8];
    snprintf(dateBuf, sizeof(dateBuf), "%02d-%02d-%04d", now.tm_mday, now.tm_mon + 1, now.tm_year + 1900);
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", now.tm_hour, now.tm_min);
    const char* dayName = isEnglish() ? dayNamesEn[now.tm_wday] : dayNamesNl[now.tm_wday];
    html += "<p style='font-weight:bold;margin:0 0 8px 0;'>" + String(dayName) + " " + String(dateBuf) + ", " + String(timeBuf) + "</p>";
  }

  html += "<p style='font-weight:bold;margin:0 0 4px 0;'>" + t("Consumentenprijs (incl. btw)", "Consumer price (incl. VAT)") + "</p>";

  // Min/max/current consumer price for today, as a simple text line.
  {
    float minCt = NAN, maxCt = NAN, currentCt = NAN;
    for (int i = 0; i < QUARTERS_PER_DAY; i++) {
      if (isnan(pricesToday[i])) continue;
      float ct = consumerPriceCt(pricesToday[i]);
      if (isnan(minCt) || ct < minCt) minCt = ct;
      if (isnan(maxCt) || ct > maxCt) maxCt = ct;
    }
    if (haveTime && !isnan(pricesToday[quarterIndex(now)])) {
      currentCt = consumerPriceCt(pricesToday[quarterIndex(now)]);
    }
    if (!isnan(minCt)) {
      html += "<p style='font-size:14px;margin:0 0 8px 0;'>";
      if (!isnan(currentCt)) html += t("Nu: ", "Now: ") + "<b>" + String(currentCt, 1) + " ct/kWh</b> &nbsp;·&nbsp; ";
      html += t("Laagste: ", "Lowest: ") + String(minCt, 1) + " ct/kWh &nbsp;·&nbsp; " + t("Hoogste: ", "Highest: ") + String(maxCt, 1) + " ct/kWh";
      html += "</p>";
    }
  }

  html += "<canvas id='chart' width='480' height='200' style='width:100%;background:#fafafa;border-radius:6px;'></canvas>";
  html += "<div style='display:flex;justify-content:space-between;color:#888;font-size:12px;padding:0 2px;'>";
  html += "<span>0</span><span>6</span><span>12</span><span>18</span><span>24</span></div>";

  html += "<script>";
  html += "const quarters=[";
  for (int i = 0; i < QUARTERS_PER_DAY; i++) {
    if (!isnan(pricesToday[i])) {
      float ct = consumerPriceCt(pricesToday[i]);
      float epexCt = pricesToday[i] * 100.0f * (1.0f + config.vat_percent / 100.0f);  // raw exchange price incl. VAT, excl. surcharge/tax
      float epexExVatCt = pricesToday[i] * 100.0f;  // raw exchange price excl. VAT — voor de tweede grafiek
      Zone z = determineZone(pricesToday[i]);
      html += "[" + String(ct, 2) + ",'" + String(zoneColor(z)) + "'," + String(epexCt, 2) + "," + String(epexExVatCt, 2) + "],";
    } else {
      html += "null,";
    }
  }
  html += "];";
  html += "const currentQuarter=" + String(haveTime ? quarterIndex(now) : -1) + ";";
  html += "const c=document.getElementById('chart');const ctx=c.getContext('2d');";
  html += "const valid=quarters.filter(k=>k!==null);";
  html += "if(valid.length>0){";
  html += "const prices=valid.map(k=>k[0]);";
  html += "const min=Math.min(...prices,0);const max=Math.max(...prices);";
  // Bar opacity reflects the raw exchange price (incl. VAT) within today's range:
  // darker/more intense = relatively higher exchange price, lighter = relatively lower.
  // Zone color (hue) still shows the consumer-price zone; this adds a second dimension
  // without a second chart.
  html += "const barWidth=c.width/quarters.length;";
  // Each bar is split into two stacked segments, proportional to how the
  // consumer price is built up (ct = epexCt + surcharge + tax): the bottom
  // segment (raw exchange price incl. VAT) drawn fairly intense, the top
  // segment (surcharge + energy tax on top of it) drawn more subtly. Split
  // fraction is computed per bar from its own values, so it's correct
  // regardless of how the bar's total height was scaled against the day's
  // min/max above.
  html += "quarters.forEach((k,i)=>{if(k===null)return;";
  html += "const barHeight=(k[0]-min)/(max-min+0.001)*(c.height-20);";
  html += "const epexFraction=k[0]>0?Math.max(0,Math.min(1,k[2]/k[0])):0;";
  html += "const epexHeight=barHeight*epexFraction;";
  html += "const barTop=c.height-barHeight;";
  html += "ctx.fillStyle=k[1];";
  html += "ctx.globalAlpha=0.80;";
  html += "ctx.fillRect(i*barWidth,barTop,barWidth-1,barHeight-epexHeight);";
  html += "ctx.globalAlpha=1.0;";
  html += "ctx.fillRect(i*barWidth,c.height-epexHeight,barWidth-1,epexHeight);";
  html += "ctx.globalAlpha=1;";
  html += "if(i===currentQuarter){ctx.strokeStyle='#000';ctx.lineWidth=2;";
  html += "ctx.strokeRect(i*barWidth,barTop,barWidth-1,barHeight);}";
  html += "});";
  html += "}else{ctx.fillText('" + t("Nog geen prijsdata beschikbaar", "No price data available yet") + "',10,100);}";
  html += "</script>";

  html += "<p style='color:#888;font-size:12px;margin-top:8px;'>";
  html += t("Weergave per kwartier. Het onderste (felle) deel van elke staaf is de kale beursprijs incl. btw; het bovenste (subtielere) deel is toeslag en energiebelasting. Zwart omrand is huidig kwartier.",
            "Display per quarter-hour. The bottom (intense) part of each bar is the raw exchange price incl. VAT; the top (subtler) part is surcharge and energy tax. Black outline marks the current quarter-hour.");
  html += "</p>";

  // ---- Tweede grafiek: alleen EPEX-prijs excl. btw, met zichtbare nullijn
  // (kale beursprijs gaat vaker negatief dan de consumentenprijs, die door
  // toeslag+belasting meestal wordt opgehoogd) ----
  html += "<p style='font-weight:bold;margin:18px 0 4px 0;'>" + t("EPEX-prijs (excl. btw)", "EPEX price (excl. VAT)") + "</p>";

  // Min/max/current EPEX price excl. VAT for today, zelfde stijl als bovenaan.
  {
    float minExVat = NAN, maxExVat = NAN, currentExVat = NAN;
    for (int i = 0; i < QUARTERS_PER_DAY; i++) {
      if (isnan(pricesToday[i])) continue;
      float exVat = pricesToday[i] * 100.0f;  // raw exchange price excl. VAT, ct/kWh
      if (isnan(minExVat) || exVat < minExVat) minExVat = exVat;
      if (isnan(maxExVat) || exVat > maxExVat) maxExVat = exVat;
    }
    if (haveTime && !isnan(pricesToday[quarterIndex(now)])) {
      currentExVat = pricesToday[quarterIndex(now)] * 100.0f;
    }
    if (!isnan(minExVat)) {
      html += "<p style='font-size:14px;margin:0 0 8px 0;'>";
      if (!isnan(currentExVat)) html += t("Nu: ", "Now: ") + "<b>" + String(currentExVat, 1) + " ct/kWh</b> &nbsp;·&nbsp; ";
      html += t("Laagste: ", "Lowest: ") + String(minExVat, 1) + " ct/kWh &nbsp;·&nbsp; " + t("Hoogste: ", "Highest: ") + String(maxExVat, 1) + " ct/kWh";
      html += "</p>";
    }
  }

  html += "<canvas id='chartEpex' width='480' height='120' style='width:100%;background:#fafafa;border-radius:6px;'></canvas>";
  html += "<div style='display:flex;justify-content:space-between;color:#888;font-size:12px;padding:0 2px;'>";
  html += "<span>0</span><span>6</span><span>12</span><span>18</span><span>24</span></div>";
  html += "<script>";
  html += "const cE=document.getElementById('chartEpex');const ctxE=cE.getContext('2d');";
  html += "const validE=quarters.filter(k=>k!==null);";
  html += "if(validE.length>0){";
  html += "const epexVals=validE.map(k=>k[3]);";
  html += "const minE=Math.min(...epexVals);const maxE=Math.max(...epexVals);";
  html += "const rangeE=(maxE-minE)||0.001;";
  html += "const barWidthE=cE.width/quarters.length;";
  html += "const zeroY=cE.height-((0-minE)/rangeE)*cE.height;";
  html += "quarters.forEach((k,i)=>{if(k===null)return;";
  html += "const yVal=cE.height-((k[3]-minE)/rangeE)*cE.height;";
  html += "const y=Math.min(yVal,zeroY);const h=Math.max(1,Math.abs(zeroY-yVal));";
  html += "ctxE.fillStyle=k[1];ctxE.globalAlpha=0.80;";
  html += "ctxE.fillRect(i*barWidthE,y,barWidthE-1,h);ctxE.globalAlpha=1;";
  html += "if(i===currentQuarter){ctxE.strokeStyle='#000';ctxE.lineWidth=2;";
  html += "ctxE.strokeRect(i*barWidthE,y,barWidthE-1,h);}";
  html += "});";
  html += "ctxE.strokeStyle='#999';ctxE.lineWidth=1;ctxE.beginPath();";
  html += "ctxE.moveTo(0,zeroY);ctxE.lineTo(cE.width,zeroY);ctxE.stroke();";
  html += "ctxE.fillStyle='#888';ctxE.font='11px Arial';ctxE.fillText('0',2,zeroY-2);";
  html += "}else{ctxE.fillText('" + t("Nog geen prijsdata beschikbaar", "No price data available yet") + "',10,60);}";
  html += "</script>";

  html += "<p style='color:#888;font-size:12px;margin-top:8px;'>" + t(
    "Kale beursprijs excl. btw, per kwartier. De nullijn is zichtbaar zodat negatieve prijzen onder de as uitsteken.",
    "Raw exchange price excl. VAT, per quarter-hour. The zero line is shown so negative prices extend below the axis."
  ) + "</p>";

  html += "</body></html>";
  return html;
}

// ---- About page: condensed — how the LEDs/zones work, plus links to the
// full README and PHILOSOPHY docs on GitHub for background reading ----
static String htmlAboutPage() {
  String html = htmlHeaderAndNav(t("uitleg", "about"), "about");

  html += "<p><b>" + t("LED-indicatie voor dynamische stroomprijzen", "LED indicator for dynamic electricity prices") + "</b></p>";
  html += "<p>" + t(
    "De software stuurt een rode en een groene LED aan op een klein kastje met een ESP8266 "
    "of ESP32. De leds geven in één oogopslag aan of het op dat moment gunstig is om "
    "elektriciteit te gebruiken bij een dynamisch energiecontract.",
    "This firmware drives a red and a green LED on a small box with an ESP8266 or ESP32. "
    "The LEDs show at a glance whether it's currently a good moment to use electricity on a "
    "dynamic energy contract."
  ) + "</p>";

  html += "<p><b>" + t("Betekenis van de LED's", "What the LEDs mean") + "</b></p><ul>";
  html += "<li>" + t("Groen: gunstig moment; gebruik gerust stroom.", "Green: favorable moment; feel free to use electricity.") + "</li>";
  html += "<li>" + t("Rood: ongunstig moment; stel groot verbruik liever uit.", "Red: unfavorable moment; better to postpone heavy usage.") + "</li>";
  html += "<li>" + t("Groen en rood tegelijk: geen duidelijk voor- of nadeel; gebruik stroom zoals gewoonlijk.", "Green and red together: no clear advantage or disadvantage; use electricity as usual.") + "</li>";
  html += "<li>" + t("Knipperend groen: extra voordelig moment (zeer lage of negatieve prijs).", "Blinking green: an extra favorable moment (very low or negative price).") + "</li>";
  html += "<li>" + t("Knipperend rood: het duurste moment van de dag; verbruik bij voorkeur uitstellen.", "Blinking red: the most expensive moment of the day; postpone usage if possible.") + "</li>";
  html += "</ul>";

  html += "<p><b>" + t("Instelbare prijsgebieden", "Configurable price zones") + "</b></p>";
  html += "<p>" + t(
    "De vier grenzen (Negatief/Laag/Midden/Hoog) die bepalen wanneer een prijs 'gunstig' of "
    "'ongunstig' is, stel je zelf in op de Instellingen-pagina. De kleuren in de grafiek "
    "volgen dezelfde grenzen als de LED's.",
    "The four thresholds (Negative/Low/Mid/High) that decide when a price counts as "
    "'favorable' or 'unfavorable' are set on the Settings page. The chart colors follow the "
    "same thresholds as the LEDs."
  ) + "</p>";

  html += "<p><b>" + t("Zonnestroom-override", "Solar feed-in override") + "</b></p>";
  html += "<p>" + t(
    "Ook wanneer de stroomprijs normaal 'rood' zou zijn, kan de groene LED toch gaan branden "
    "als je zonnepanelen op dat moment voldoende stroom terugleveren (gemeten via de "
    "P1-meter). Deze override werkt alleen in situaties waarin normaal de rode LED zou "
    "branden; bij groen verandert er niets.",
    "Even when the price would normally be 'red', the green LED can still light up if your "
    "solar panels are feeding back enough power at that moment (measured via the P1 meter). "
    "This override only applies where the red LED would otherwise be lit; nothing changes "
    "when it's already green."
  ) + "</p>";

  html += "<p><b>" + t("Hardware-aansluiting", "Hardware wiring") + "</b></p>";
  html += "<p><u>ESP8266</u></p><ul>";
  html += "<li>" + t("Rode LED: D6 (GPIO12)", "Red LED: D6 (GPIO12)") + "</li>";
  html += "<li>" + t("Groene LED: D7 (GPIO13)", "Green LED: D7 (GPIO13)") + "</li>";
  html += "</ul>";
  html += "<p><u>ESP32</u></p><ul>";
  html += "<li>" + t("Rode LED: GPIO25", "Red LED: GPIO25") + "</li>";
  html += "<li>" + t("Groene LED: GPIO26", "Green LED: GPIO26") + "</li>";
  html += "</ul>";

  html += "<p><b>" + t("Meer lezen", "Further reading") + "</b></p>";
  html += "<p>" + t("Volledige achtergrond en filosofie van dit project:", "Full background and philosophy of this project:") + "</p>";
  html += "<ul>";
  html += "<li><a href='https://github.com/Poppinkpop/ESP_dynamic_prices_led_display/blob/main/README.md' target='_blank'>README.md</a></li>";
  html += "<li><a href='https://github.com/Poppinkpop/ESP_dynamic_prices_led_display/blob/main/PHILOSOPHY.md' target='_blank'>PHILOSOPHY.md</a></li>";
  html += "</ul>";

  html += "</body></html>";
  return html;
}

// ---- Settings page: compact (mobile-friendly), includes price breakdown,
// zone-color legend, and the EPEX bidding zone chooser (shown in both NL
// and EN — see CLAUDE.md, one shared config field regardless of UI language) ----
static String htmlSettingsPage() {
  String html = htmlHeaderAndNav(t("instellingen", "settings"), "settings");

  html += "<form method='POST' action='/settings'>";

  html += "<fieldset><legend>" + t("Taal / Language", "Language / Taal") + "</legend>";
  html += "<div class='row'><label>" + t("Taal", "Language") + "</label>";
  html += "<select name='ui_language' onchange='this.form.submit()'>";
  html += String("<option value='nl'") + (!isEnglish() ? " selected" : "") + ">Nederlands</option>";
  html += String("<option value='en'") + (isEnglish() ? " selected" : "") + ">English</option>";
  html += "</select></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>" + t("Prijsgebieden (ct/kWh, consumentenprijs)", "Price zones (ct/kWh, consumer price)") + "</legend>";
  html += "<p style='font-size:13px;color:#555;margin:4px 0 8px 0;'>" + t(
    "Kleurcode: Negatief en Laag = groen &middot; Midden = oranje &middot; Hoog en Zeer hoog = rood.",
    "Color code: Negative and Low = green &middot; Mid = orange &middot; High and Very high = red."
  ) + "</p>";
  html += "<div class='row'><label><span class='swatch' style='background:" + String(zoneColor(ZONE_NEGATIVE)) + "'></span>" +
          t("Negatief (onder dit)", "Negative (below this)") + "</label>";
  html += "<input name='threshold_negative' type='number' step='0.1' value='" + String(config.threshold_negative, 1) + "'></div>";
  html += "<div class='row'><label><span class='swatch' style='background:" + String(zoneColor(ZONE_LOW)) + "'></span>" +
          t("Laag (t/m dit)", "Low (up to this)") + "</label>";
  html += "<input name='threshold_low' type='number' step='0.1' value='" + String(config.threshold_low, 1) + "'></div>";
  html += "<div class='row'><label><span class='swatch' style='background:" + String(zoneColor(ZONE_MID)) + "'></span>" +
          t("Midden (t/m dit)", "Mid (up to this)") + "</label>";
  html += "<input name='threshold_mid' type='number' step='0.1' value='" + String(config.threshold_mid, 1) + "'></div>";
  html += "<div class='row'><label><span class='swatch' style='background:" + String(zoneColor(ZONE_HIGH)) + "'></span>" +
          t("Hoog (t/m dit; erboven Zeer hoog)", "High (up to this; above is Very high)") + "</label>";
  html += "<input name='threshold_high' type='number' step='0.1' value='" + String(config.threshold_high, 1) + "'></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>" + t("Prijsopbouw (consumentenprijs in ct/kWh)", "Price breakdown (consumer price in ct/kWh)") + "</legend>";
  if (!isEnglish()) {
    html += "<p style='font-size:13px;color:#555;margin:4px 0 8px 0;'>Standaardwaarden zijn Nederlandse 2025-tarieven "
            "(21% btw, energiebelasting incl. btw). Pas aan naar jouw eigen contract/land.</p>";
  } else {
    html += "<p style='font-size:13px;color:#555;margin:4px 0 8px 0;'>Defaults ship with Dutch 2025 rates "
            "(21% VAT, energy tax incl. VAT). Adjust these to match your own contract/country.</p>";
  }
  html += "<div class='row'><label>" + t("EPEX-prijs + btw (automatisch)", "Exchange price + VAT (automatic)") + "</label>";
  html += "<input value='" + t("automatisch", "automatic") + "' disabled style='color:#888;background:#f0f0f0;'></div>";
  html += "<div class='row'><label>" + t("Btw-percentage", "VAT percentage") + "</label>";
  html += "<input name='vat_percent' type='number' step='0.1' value='" + String(config.vat_percent, 1) + "'></div>";
  html += "<div class='row'><label>" + t("Leverancierstoeslag (incl. btw)", "Supplier surcharge (VAT included)") + "</label>";
  html += "<input name='surcharge_ct' type='number' step='0.1' value='" + String(config.surcharge_ct, 1) + "'></div>";
  html += "<div class='row'><label>" + t("Energiebelasting (incl. btw)", "Energy tax (VAT included)") + "</label>";
  html += "<input name='energy_tax_ct' type='number' step='0.1' value='" + String(config.energy_tax_ct, 1) + "'></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>" + t("Zonnestroom-override", "Solar feed-in override") + "</legend>";
  html += "<div class='row'><label>" + t("Grens teruglevering (Watt)", "Feed-in threshold (Watt)") + "</label>";
  html += "<input name='solar_feedin_threshold_watt' type='number' step='1' value='" + String((int)config.solar_feedin_threshold_watt) + "'></div>";
  html += "</fieldset>";

  html += "<fieldset><legend>" + t("Regio", "Region") + "</legend>";
  {
    // Shown in both NL and EN — it's one shared config.bidding_zone field
    // regardless of which language you set it from (KIS: no per-language
    // duplication). Previously EN-only, which confusingly let a zone change
    // made in English silently affect the Dutch UI too — see CLAUDE.md.
    html += "<div class='row'><label>" + t("EPEX-prijsgebied", "EPEX bidding zone") + "</label>";
    html += "<select name='bidding_zone'>";
    struct { const char* code; const char* labelNl; const char* labelEn; } zones[] = {
      {"NL", "Nederland (NL)", "Netherlands (NL)"},
      {"BE", "België (BE)", "Belgium (BE)"},
      {"DE-LU", "Duitsland/Luxemburg (DE-LU)", "Germany/Luxembourg (DE-LU)"},
      {"FR", "Frankrijk (FR)", "France (FR)"},
      {"AT", "Oostenrijk (AT)", "Austria (AT)"},
      {"DK1", "Denemarken West (DK1)", "Denmark West (DK1)"},
      {"DK2", "Denemarken Oost (DK2)", "Denmark East (DK2)"},
    };
    for (auto &zone : zones) {
      html += String("<option value='") + zone.code + "'" + (strcmp(config.bidding_zone, zone.code) == 0 ? " selected" : "") + ">" + t(zone.labelNl, zone.labelEn) + "</option>";
    }
    html += "</select></div>";
    html += "<p style='font-size:12px;color:#888;margin:4px 0 0 0;'>" + t(
      "Alleen EPEX-prijsgebieden — zie de energy-charts.info API voor de volledige lijst als jouw gebied er niet bij staat.",
      "EPEX bidding zones only — see the energy-charts.info API for the full zone list if yours isn't in the dropdown."
    ) + "</p>";
  }
  {
    // Named presets instead of a raw POSIX TZ string — much friendlier, and
    // (unlike a fixed +1/+2 offset) still handles the DST switch twice a
    // year automatically. All EPEX zones currently offered above (NL, BE,
    // DE-LU, FR, AT, DK1, DK2) share the same CET/CEST rule, so most users
    // just pick the first option; the others are here for when non-EPEX or
    // future zones are added. "Custom" reveals a raw-string field for edge
    // cases, without needing a firmware update to support a new region.
    struct { const char* value; const char* labelNl; const char* labelEn; } tzPresets[] = {
      {"CET-1CEST,M3.5.0,M10.5.0/3", "Midden-Europa (CET/CEST) — Amsterdam, Berlijn, Parijs, Brussel, Wenen, Kopenhagen", "Central Europe (CET/CEST) — Amsterdam, Berlin, Paris, Brussels, Vienna, Copenhagen"},
      {"GMT0BST,M3.5.0/1,M10.5.0",   "West-Europa (GMT/BST) — Londen, Lissabon, Dublin", "Western Europe (GMT/BST) — London, Lisbon, Dublin"},
      {"EET-2EEST,M3.5.0/3,M10.5.0/4","Oost-Europa (EET/EEST) — Helsinki, Athene, Boekarest", "Eastern Europe (EET/EEST) — Helsinki, Athens, Bucharest"},
      {"UTC0", "UTC (geen zomertijd)", "UTC (no daylight saving)"},
    };
    bool matchesPreset = false;
    html += "<div class='row'><label>" + t("Tijdzone", "Timezone") + "</label>";
    html += "<select id='tz_preset' onchange=\"document.getElementById('timezone').value=this.value=='custom'?'':this.value;document.getElementById('tz_custom_row').style.display=this.value=='custom'?'flex':'none';\">";
    for (auto &preset : tzPresets) {
      bool selected = strcmp(config.timezone, preset.value) == 0;
      if (selected) matchesPreset = true;
      html += String("<option value='") + preset.value + "'" + (selected ? " selected" : "") + ">" + t(preset.labelNl, preset.labelEn) + "</option>";
    }
    html += String("<option value='custom'") + (!matchesPreset ? " selected" : "") + ">" + t("Aangepast (geavanceerd)", "Custom (advanced)") + "</option>";
    html += "</select></div>";
    html += "<div class='row' id='tz_custom_row' style='display:" + String(matchesPreset ? "none" : "flex") + "'>";
    html += "<label>" + t("Eigen POSIX TZ-string", "Custom POSIX TZ string") + "</label>";
    html += "<input id='timezone' name='timezone' value='" + String(config.timezone) + "'></div>";
  }
  html += "</fieldset>";

  html += "<fieldset><legend>MQTT</legend>";
  html += "<div class='row'><label>" + t("Broker", "Broker") + "</label>";
  html += "<input name='mqtt_broker' value='" + String(config.mqtt_broker) + "'></div>";
  html += "<div class='row'><label>" + t("Poort", "Port") + "</label>";
  html += "<input name='mqtt_port' type='number' value='" + String(config.mqtt_port) + "'></div>";
  html += "<div class='row'><label>" + t("P1-topic (Domoticz-uitvoer)", "P1 topic (Domoticz output)") + "</label>";
  html += "<input name='mqtt_topic_p1' value='" + String(config.mqtt_topic_p1) + "'></div>";
  html += "<p style='font-size:12px;color:#888;margin:4px 0 8px 0;'>" + t(
    "Dit topic wordt alleen gelezen (invoer voor de zonnestroom-override), niet door de ESP gepubliceerd.",
    "This topic is only read (input for the solar feed-in override), not published by the ESP."
  ) + "</p>";
  html += "<p style='font-size:13px;font-weight:bold;margin:10px 0 4px 0;'>" + t("Wat de ESP zelf publiceert:", "What the ESP itself publishes:") + "</p>";
  html += "<p style='font-size:12px;color:#555;margin:0 0 8px 0;'>" + t(
    "Automatisch en 'retained' (Home Assistant/Domoticz MQTT Discovery — geen instelling nodig):",
    "Automatic and retained (Home Assistant/Domoticz MQTT Discovery — no setting needed):"
  ) + "</p>";
  html += "<ul style='font-size:12px;color:#555;margin:0 0 8px 0;padding-left:18px;'>";
  html += "<li><code>esp_led/price/state</code> — " + t("huidige consumentenprijs (ct/kWh)", "current consumer price (ct/kWh)") + "</li>";
  html += "<li><code>esp_led/price/zone</code> — " + t("huidig prijsgebied (bijv. zone_low, zone_high)", "current price zone (e.g. zone_low, zone_high)") + "</li>";
  html += "</ul>";
  html += "<p style='font-size:12px;color:#888;margin:0;'>" + t(
    "Deze twee topics zijn beschikbaar om af te nemen door andere systemen (bijv. Home Assistant of Domoticz) — er is geen apart topic in te stellen.",
    "These two topics are available for other systems (e.g. Home Assistant or Domoticz) to consume — there is no separate topic to configure."
  ) + "</p>";
  html += "</fieldset>";

  html += "<button type='submit'>" + t("Opslaan", "Save") + "</button>";
  html += "</form>";

  html += "<p style='color:#888;font-size:12px;margin-top:16px;'>" + t(
    "Vastrechtkosten en de teruggave energiebelasting blijven buiten beschouwing.",
    "A fixed standing charge and any energy-tax rebate are not included."
  ) + "</p>";

  html += "</body></html>";
  return html;
}

// ---- Debug page: live status + startup log (normal + optional verbose),
// default tab until everything is ready ----
static String htmlDebugPage() {
  struct tm now;
  bool haveTime = timeAvailable(now);

  String html = htmlHeaderAndNav("debug", "debug");

  html += "<div class='status'>";
  html += t("IP-adres: ", "IP address: ") + WiFi.localIP().toString() + " (" + String(HOSTNAME) + ".local)<br>";
  html += t("Tijd gesynchroniseerd (NTP): ", "Time synchronized (NTP): ") + "<b>" + String(haveTime ? t("JA","YES") : t("NEE","NO")) + "</b><br>";
  html += "MQTT: <b>" + String(mqttClient.connected() ? t("VERBONDEN","CONNECTED") : t("NIET VERBONDEN","NOT CONNECTED")) + "</b> (" +
          String(config.mqtt_broker) + ":" + String(config.mqtt_port) + ")<br>";
  html += t("P1-data ontvangen: ", "P1 data received: ") + "<b>" + String(p1DataReceived ? t("JA","YES") : t("NEE","NO")) + "</b>";
  if (p1DataReceived) html += t(" (laatste teruglevering: ", " (last feed-in: ") + String(feedInWatt, 0) + " W)";
  html += "<br>";
  html += t("Vrij heap: ", "Free heap: ") + String((unsigned)ESP.getFreeHeap()) + " bytes<br>";
  html += t("Uptime: ", "Uptime: ") + String(millis() / 1000) + " s<br>";
  html += t("Alles in orde: ", "All systems ready: ") + "<b>" + String(allSystemsReady() ? t("JA","YES") : t("NOG NIET","NOT YET")) + "</b><br>";
  html += t("Opeenvolgende mislukte ophaalpogingen: ", "Consecutive failed fetch attempts: ") + "<b>" + String(consecutiveFailures) + "</b><br>";
  html += t("Uitgebreide logging: ", "Verbose logging: ") + "<b>" + String(verboseLoggingActive ? t("AAN","ON") : t("UIT","OFF")) + "</b>";
  html += "</div>";

  html += "<form method='POST' action='/debug/verbose_logging' style='display:inline-block;'>";
  html += "<input type='hidden' name='action' value='" + String(verboseLoggingActive ? "off" : "on") + "'>";
  html += "<button type='submit'>" + t("Uitgebreide logging ", "Verbose logging ") + String(verboseLoggingActive ? t("uitzetten","off") : t("aanzetten","on")) + "</button>";
  html += "</form>";

  html += "<p style='font-weight:bold;margin-top:14px;'>" + t("Opstartlog (vanaf WiFi-verbinding):", "Startup log (from WiFi connection):") + "</p>";
  html += "<pre style='background:#222;color:#0f0;padding:10px;border-radius:6px;font-size:12px;";
  html += "overflow-x:auto;white-space:pre-wrap;'>" + debugLog + "</pre>";

  if (verboseLoggingActive || debugLogVerbose.length() > 0) {
    html += "<p style='font-weight:bold;margin-top:14px;'>" + t("Uitgebreide log (HTTP-statusregel, headers, heap):", "Verbose log (HTTP status line, headers, heap):") + "</p>";
    html += "<pre style='background:#222;color:#0af;padding:10px;border-radius:6px;font-size:12px;";
    html += "overflow-x:auto;white-space:pre-wrap;'>" + debugLogVerbose + "</pre>";
  }

  html += "<form method='POST' action='/debug/restart' onsubmit=\"return confirm('" + t("ESP nu herstarten?", "Restart the ESP now?") + "');\">";
  html += "<button type='submit' style='background:#e53935;color:#fff;border:none;'>" + t("Herstart ESP", "Restart ESP") + "</button>";
  html += "</form>";

  html += "<p style='color:#888;font-size:12px;'>" + t(
    "Deze pagina is de standaard-startpagina totdat tijd, MQTT en P1-data allemaal in orde zijn — daarna is dat de Grafiek-pagina.",
    "This page is the default start page until time, MQTT and P1 data are all ready — after that it's the Chart page."
  ) + "</p>";

  html += "</body></html>";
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
    "<html><body><p>" + t("ESP herstart nu...", "Restarting ESP now...") + "</p></body></html>");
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

  if (webServer.hasArg("vat_percent"))   config.vat_percent   = webServer.arg("vat_percent").toFloat();
  if (webServer.hasArg("surcharge_ct"))  config.surcharge_ct  = webServer.arg("surcharge_ct").toFloat();
  if (webServer.hasArg("energy_tax_ct")) config.energy_tax_ct = webServer.arg("energy_tax_ct").toFloat();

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
  forceRefetchPrices();      // always re-fetch on save, so the chart reflects the current settings immediately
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
