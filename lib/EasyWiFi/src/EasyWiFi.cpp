#include "EasyWiFi.h"

#if defined(ESP8266)
#include <ESP8266WiFi.h>
#elif defined(ESP32)
#include <WiFi.h>
#else
#error EasyWiFi requires ESP8266 or ESP32 Arduino
#endif

void EasyWiFi::begin(const String &ssid, const String &password) {
  ssid_ = ssid;
  password_ = password;
  WiFi.persistent(false);
#ifdef ESP32
  if (hostname_.length()) WiFi.setHostname(hostname_.c_str());
#endif
  WiFi.mode(WIFI_STA);
#ifdef ESP8266
  if (hostname_.length()) WiFi.setHostname(hostname_.c_str());
#endif
  // Own retries, including the first boot with no router in range.
  WiFi.setAutoReconnect(false);
  if (!apName_.length()) {
    String prefix = hostname_.length() ? hostname_ : String("ESP");
    apName_ = prefix.substring(0, 20) + "-Setup-" + WiFi.macAddress().substring(12);
  }
  offlineSince_ = millis();
  if (ssid_.length()) connect(offlineSince_);
  else startAP(offlineSince_);
}

void EasyWiFi::connect(uint32_t now) {
  attemptAt_ = now;
  connecting_ = true;
  WiFi.begin(ssid_.c_str(), password_.c_str());
}

void EasyWiFi::startAP(uint32_t now) {
  if (!fallback_) {
    fallback_ = true;
    lastActivity_ = now;
  }
  apAttemptAt_ = now;
  if (!WiFi.mode(WIFI_AP_STA) || !WiFi.softAP(apName_.c_str(), apPassword_.c_str())) {
    // A failed softAP() can leave the AP interface enabled.
    WiFi.mode(WIFI_STA);
    return;
  }
  apActive_ = true;
  lastActivity_ = millis();
  if (apStarted_) apStarted_();
}

void EasyWiFi::noteActivity() {
  if (apActive_) lastActivity_ = millis();
}

void EasyWiFi::loop() {
  const uint32_t now = millis();
  const bool configured = ssid_.length() != 0;
  if (configured && WiFi.status() == WL_CONNECTED && uint32_t(WiFi.localIP()) != 0) {
    if (online_) return;
    // Start normal services only after shutting down the setup interface.
    if (!WiFi.mode(WIFI_STA)) return;
    connecting_ = fallback_ = false;
    if (apActive_) {
      apActive_ = false;
      if (apStopped_) apStopped_();
    }
    online_ = true;
    if (connected_) connected_();
    return;
  }

  if (online_) {
    online_ = false;
    offlineSince_ = now;
    if (disconnected_) disconnected_();
    connect(now);
  }

  if (!configured || now - offlineSince_ >= fallbackDelay_) {
    if (!apActive_ && (!fallback_ || now - apAttemptAt_ >= retryInterval_)) {
      startAP(now);
    }
  }
  if (!configured) return;

  if (fallback_ && idleTimeout_ && millis() - lastActivity_ >= idleTimeout_) {
    ESP.restart();
    return;
  }
  if (connecting_ && now - attemptAt_ >= connectTimeout_) {
    WiFi.disconnect(false, false);  // Keep radio, AP and credentials intact.
    connecting_ = false;
  }
  if (!connecting_ && now - attemptAt_ >= retryInterval_) connect(now);
}
