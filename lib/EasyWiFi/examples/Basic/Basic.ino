#include <EasyWiFi.h>
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif

EasyWiFi wifi;

void setup() {
  Serial.begin(115200);
  wifi.setHostname("MyDevice");
  // wifi.setAP("MyDevice-Setup", "replace-with-a-unique-password");
  wifi.onConnected([] {
    Serial.print("Online: ");
    Serial.println(WiFi.localIP());
    // Start normal network services here.
  });
  wifi.onDisconnected([] { Serial.println("Offline, retrying"); });
  wifi.onAPStarted([] {
    Serial.print("Setup AP: ");
    Serial.println(WiFi.softAPIP());
    // Start your provisioning server here. Call wifi.noteActivity() on interaction.
  });
  wifi.onAPStopped([] { Serial.println("Setup AP stopped"); });
  wifi.begin("YOUR_SSID", "YOUR_PASSWORD");  // Use "" as SSID for first-time setup.
}

void loop() {
  wifi.loop();
  // Poll buttons, serial configuration and other local services here.
}
