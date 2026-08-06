#pragma once

// ===================== PLATFORM (ESP8266 vs ESP32) =====================
// One central place for the platform-specific includes and the WebServerType
// typedef, so any module needing WiFi/WebServer/mDNS/HTTPS just includes
// platform.h instead of repeating this ifdef block.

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
