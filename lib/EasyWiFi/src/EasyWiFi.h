#pragma once

#include <Arduino.h>
#include <functional>

// Configure once before begin(), then poll from the application's loop().
class EasyWiFi {
 public:
  using Callback = std::function<void()>;

  void setHostname(const String &name) { hostname_ = name; }
  void setAP(const String &name, const String &password = "") {
    apName_ = name;
    apPassword_ = password;
  }
  void setConnectTimeout(uint32_t ms) { connectTimeout_ = ms; }
  void setRetryInterval(uint32_t ms) { retryInterval_ = ms; }
  void setApFallbackDelay(uint32_t ms) { fallbackDelay_ = ms; }
  void setApIdleTimeout(uint32_t ms) { idleTimeout_ = ms; }

  void onConnected(Callback cb) { connected_ = cb; }
  void onDisconnected(Callback cb) { disconnected_ = cb; }
  void onAPStarted(Callback cb) { apStarted_ = cb; }
  void onAPStopped(Callback cb) { apStopped_ = cb; }

  void begin(const String &ssid, const String &password = "");
  void loop();
  void noteActivity();
  bool isConnected() const { return online_; }
  bool isAPActive() const { return apActive_; }

 private:
  void connect(uint32_t now);
  void startAP(uint32_t now);

  String hostname_, ssid_, password_, apName_, apPassword_;
  Callback connected_, disconnected_, apStarted_, apStopped_;
  uint32_t connectTimeout_ = 15000;
  uint32_t retryInterval_ = 30000;
  uint32_t fallbackDelay_ = 180000;
  uint32_t idleTimeout_ = 3600000;
  uint32_t offlineSince_ = 0, attemptAt_ = 0, apAttemptAt_ = 0, lastActivity_ = 0;
  bool online_ = false, connecting_ = false, apActive_ = false, fallback_ = false;
};
