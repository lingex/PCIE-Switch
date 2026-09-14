#include <EasyConfigMaintenance.h>
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <Ticker.h>
#include <OneButton.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPUpdateServer.h>
#include <ESP8266mDNS.h>
#include <ArduinoOTA.h>
extern "C" {
#include <espnow.h>
}
#include "Checksum.h"
#include <stdlib.h>

EasyConfigMaintenance serialConfig(Serial, LittleFS, 4096);

#define PIN_LED 4     // LED指示灯
#define PIN_BTN 0    // WAKE按钮(BOOT0)
#define PIN_STATUS 13 // 电脑开机状态检测
#define PIN_PWR 5    // 继电器供电（输出并在电源按钮上）

String firmwareVersion = "V0.4";
String filesystemVersion = "";
unsigned long sysBootTime;
const String dev_name = "PCIE-SW-V2.1";

constexpr unsigned long POWER_PRESS_DURATION_MS = 500;
constexpr unsigned long FORCE_POWER_PRESS_DURATION_MS = 10000;
constexpr size_t ESPNOW_MAX_PAYLOAD = 250;
constexpr size_t RECENT_UID_COUNT = 8;
constexpr const char *CONFIG_FILE = "/config.json";
constexpr const char *CONFIG_TEMP_FILE = "/config.tmp";
constexpr const char *CONFIG_BACKUP_FILE = "/config.bak";
constexpr size_t CONFIG_FILE_MAX_SIZE = 4 * 1024;
constexpr size_t CONFIG_JSON_CAPACITY = 6 * 1024;


// 连接wifi配置
String ssid = "";
String password = "";
String deviceId = dev_name;
long timeRssi;
bool provisioningMode = false;

// wifi连接
WiFiClient client;
ESP8266WebServer webServer(80);
ESP8266HTTPUpdateServer updateServer;

long timeBtn;
Ticker ticker;
OneButton btnTest = OneButton(PIN_BTN, true, false); // pin, activeLow

char msgBuffer[512];
char espNowPayloadBuffer[ESPNOW_MAX_PAYLOAD + 1] = {0};
uint8_t espNowSenderMac[6] = {0};
uint8_t espNowPayloadLen = 0;
bool espNowMessagePending = false;
String recentCommandUids[RECENT_UID_COUNT];
size_t recentCommandUidIndex = 0;
String lastEspNowDebugMsg;

String clientId = dev_name;

String powerState = "OFF";

// put function declarations here:
void btnTick();
void onTestBtnClick();
bool connectWifi();

void loopPrintDebugMsg();
void loopTestButton();
void loopReport();
void loopProcessEspNow();

String readFile(const char *path);
bool loadDeviceConfig(bool recoverFiles = true, String *errorMessage = nullptr);
bool saveDeviceConfig();
bool validateDeviceConfig(JsonDocument &doc, String &errorMessage);
bool stageConfigDocument(JsonDocument &doc, bool &hadPreviousConfig, String &errorMessage);
void finishStagedConfig(bool keepNewConfig, bool hadPreviousConfig);
void initEspNow();
void onEspNowRecv(uint8_t *mac_addr, uint8_t *data, uint8_t len);
bool isDuplicateCommandUid(const String &uid);
void rememberCommandUid(const String &uid);
bool shouldHandleEspNowCommand(const String &targetId);
bool validateCommandChecksum(JsonDocument &doc, String &providedChecksum, String &calculatedChecksum);
void executePowerAction(unsigned long durationMs);
void executePowerCommand(const String &cmd);

void initWebServer();
void webRoot();
void webProvision();
void webScanNetworks();
void webSaveWifi();
void webNotFound();
void webVueJs();
void webAxiosJs();
void webStatus();
void webDeviceInfo();
void webVersion();
void webMockClick();
void webReboot();
void webWifiInfo();
void webConfigFileGet();
void webConfigFileSave();
void webSendJsonError(int statusCode, const String &message);

void setup()
{
  Serial.setRxBufferSize(2048);
  Serial.begin(115200);
  Serial.println("Booting...");
  sysBootTime = millis();

  pinMode(PIN_LED, OUTPUT);    // LED灯
  pinMode(PIN_BTN, INPUT);    // 测试按钮
  pinMode(PIN_STATUS, INPUT);  // 电脑开机状态检测
  digitalWrite(PIN_PWR, LOW);
  pinMode(PIN_PWR, OUTPUT);    // PWR   电脑开机键

  // 绑定点击事件处理
  btnTest.attachClick(onTestBtnClick);
  ticker.attach_ms(20, btnTick);

  // 从文件加载配置
  LittleFSConfig fsConfig;
  fsConfig.setAutoFormat(false);
  LittleFS.setConfig(fsConfig);
  bool littleFSSuccess = LittleFS.begin();
  Serial.println(littleFSSuccess ? "LittleFS init success" : "An Error has occurred while mounting LittleFS");
  loadDeviceConfig();
  serialConfig.begin("PCIE-Switch", littleFSSuccess,
      [](const String &content, String &error) {
        DynamicJsonDocument doc(CONFIG_JSON_CAPACITY);
        const auto result = deserializeJson(doc, content);
        if (result) { error = result.c_str(); return false; }
        return validateDeviceConfig(doc, error);
      }, [] { ESP.restart(); });
  filesystemVersion = readFile("/filesystem-version.txt");
  Serial.printf("firmware=%s,filesystem=%s\n", firmwareVersion.c_str(), filesystemVersion.c_str());

  // 初始化WebServer（路由会根据运行模式返回不同页面）
  initWebServer();

  // 尝试从文件读取已保存的 WiFi 配置并连接
  // 如果没有配置或连接失败，则进入配网 (provisioning) 模式
  if (!connectWifi()) {
    Serial.println("Entering provisioning (AP) mode");
    provisioningMode = true;
    // 启动AP以便用户连接并访问配网页面
    // startProvisionAP will also set WiFi mode appropriately
    // and we keep webServer running to accept requests
    // Start AP with device-specific name
    String apName = deviceId + "-Setup-" + WiFi.macAddress().substring(12);
    WiFi.mode(WIFI_AP_STA);
    bool apOk = WiFi.softAP(apName.c_str());
    if (apOk) {
      Serial.printf("AP \"%s\" started, IP=%s\n", apName.c_str(), WiFi.softAPIP().toString().c_str());
    } else {
      Serial.println("Failed to start AP");
    }
  }

  initEspNow();

  // 开启mDns
  MDNS.begin("computer");

  // ArduinoOTA
  ArduinoOTA.setHostname(deviceId.c_str());
  ArduinoOTA.onStart([]() {
    String type = (ArduinoOTA.getCommand() == U_FLASH) ? "firmware" : "filesystem";
    Serial.println("OTA Start: " + type);
    if (ArduinoOTA.getCommand() == U_FS) { serialConfig.setMounted(false); LittleFS.end(); }
  });
  ArduinoOTA.onEnd([]() { Serial.println("\nOTA End"); });
  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    Serial.printf("OTA Progress: %u%%\r", progress * 100 / total);
  });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("OTA Error[%u]: ", error);
    if (error == OTA_AUTH_ERROR) Serial.println("Auth Failed");
    else if (error == OTA_BEGIN_ERROR) Serial.println("Begin Failed");
    else if (error == OTA_CONNECT_ERROR) Serial.println("Connect Failed");
    else if (error == OTA_RECEIVE_ERROR) Serial.println("Receive Failed");
    else if (error == OTA_END_ERROR) Serial.println("End Failed");
  });
  ArduinoOTA.begin();
  Serial.println("ArduinoOTA ready");
}

void loop()
{
  serialConfig.poll();
  ArduinoOTA.handle();
  loopPrintDebugMsg();
  loopProcessEspNow();
  webServer.handleClient();
  MDNS.update();
  loopTestButton();
}

void loopPrintDebugMsg()
{
  if (millis() - timeRssi > 2000)
  {
    int rssi = WiFi.RSSI();
    Serial.printf("Wifi信号接收强度:%ddBm\n", rssi);
    timeRssi = millis();
    int value = digitalRead(PIN_STATUS);
    Serial.printf("开机状态:%d\n", value);
  }
}

// 测试按钮按下，模拟电脑电源按钮和重启按钮按下
void loopTestButton()
{
  if (millis() - timeBtn > 100)
  {
    int value = digitalRead(PIN_BTN);
    timeBtn = millis();
    if (value == 0)
    {
      // 按下导通
      digitalWrite(PIN_PWR, HIGH);
      digitalWrite(PIN_LED, LOW);
    }
    else
    {
      // 未按下，不导通
      digitalWrite(PIN_PWR, LOW);
      digitalWrite(PIN_LED, HIGH);
    }
  }
}

void btnTick()
{
  btnTest.tick();
}

void onTestBtnClick()
{
  Serial.printf("test button click\n");
}

bool connectWifi()
{
  if (ssid.length() == 0) {
    Serial.println("No SSID configured");
    return false;
  }

  Serial.printf("WiFi connecting:%s\n", ssid.c_str());
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(deviceId.c_str());
  WiFi.begin(ssid.c_str(), password.c_str());

  pinMode(PIN_LED, OUTPUT);
  unsigned long start = millis();
  const unsigned long timeout = 15000; // 15s timeout
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeout)
  {
  serialConfig.poll();
    digitalWrite(PIN_LED, HIGH);
    delay(200);
    digitalWrite(PIN_LED, LOW);
    delay(200);
    Serial.printf(".");
  }

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("\nWiFi connect failed or timed out");
    return false;
  }

  Serial.println("\nWiFi connected");
  Serial.printf("IP address: %s\r\n", WiFi.localIP().toString().c_str());
  Serial.printf("mac address: %s\r\n", WiFi.macAddress().c_str());
  digitalWrite(PIN_LED, HIGH);
  return true;
}

void resetDeviceConfigValues()
{
  deviceId = dev_name;
  clientId = deviceId;
  ssid = "";
  password = "";
}

bool validateDeviceConfig(JsonDocument &doc, String &errorMessage)
{
  if (!doc.is<JsonObject>()) {
    errorMessage = "Config JSON root must be an object";
    return false;
  }

  JsonVariant idNode = doc["id"];
  if (!idNode.isNull()) {
    if (!idNode.is<const char *>()) {
      errorMessage = "\"id\" must be a string";
      return false;
    }
    if (strlen(idNode.as<const char *>()) > 64) {
      errorMessage = "\"id\" must not exceed 64 bytes";
      return false;
    }
  }

  JsonVariant wifiNode = doc["wifi"];
  if (!wifiNode.isNull()) {
    if (!wifiNode.is<JsonObject>()) {
      errorMessage = "\"wifi\" must be an object";
      return false;
    }

    JsonVariant ssidNode = wifiNode["ssid"];
    if (!ssidNode.isNull()) {
      if (!ssidNode.is<const char *>()) {
        errorMessage = "\"wifi.ssid\" must be a string";
        return false;
      }
      if (strlen(ssidNode.as<const char *>()) > 32) {
        errorMessage = "\"wifi.ssid\" must not exceed 32 bytes";
        return false;
      }
    }

    JsonVariant passwordNode = wifiNode["password"];
    if (!passwordNode.isNull()) {
      if (!passwordNode.is<const char *>()) {
        errorMessage = "\"wifi.password\" must be a string";
        return false;
      }
      if (strlen(passwordNode.as<const char *>()) > 64) {
        errorMessage = "\"wifi.password\" must not exceed 64 bytes";
        return false;
      }
    }
  }

  errorMessage = "";
  return true;
}

void applyDeviceConfig(JsonDocument &doc)
{
  resetDeviceConfigValues();

  JsonVariant idNode = doc["id"];
  if (!idNode.isNull()) {
    String configId = idNode.as<String>();
    if (configId.length() > 0) {
      deviceId = configId;
      clientId = configId;
    }
  }

  JsonVariant wifiNode = doc["wifi"];
  if (!wifiNode.isNull()) {
    JsonVariant ssidNode = wifiNode["ssid"];
    JsonVariant passwordNode = wifiNode["password"];
    if (!ssidNode.isNull()) ssid = ssidNode.as<String>();
    if (!passwordNode.isNull()) password = passwordNode.as<String>();
  }
}

bool loadDeviceConfig(bool recoverFiles, String *errorMessage)
{
  if (recoverFiles) {
    LittleFS.remove(CONFIG_TEMP_FILE);
    if (!LittleFS.exists(CONFIG_FILE) && LittleFS.exists(CONFIG_BACKUP_FILE)) {
      LittleFS.rename(CONFIG_BACKUP_FILE, CONFIG_FILE);
    } else if (LittleFS.exists(CONFIG_FILE)) {
      LittleFS.remove(CONFIG_BACKUP_FILE);
    }
  }

  if (!LittleFS.exists(CONFIG_FILE)) {
    resetDeviceConfigValues();
    const String error = String(CONFIG_FILE) + " not found, using defaults";
    Serial.println(error);
    if (errorMessage != nullptr) *errorMessage = error;
    return false;
  }

  File file = LittleFS.open(CONFIG_FILE, "r");
  if (!file) {
    const String error = "Unable to open config file";
    Serial.println(error);
    if (errorMessage != nullptr) *errorMessage = error;
    return false;
  }
  if (file.size() > CONFIG_FILE_MAX_SIZE) {
    file.close();
    const String error = "Config file is too large";
    Serial.println(error);
    if (errorMessage != nullptr) *errorMessage = error;
    return false;
  }

  DynamicJsonDocument doc(CONFIG_JSON_CAPACITY);
  auto err = deserializeJson(doc, file);
  file.close();
  if (err) {
    const String error = "Invalid config JSON: " + String(err.c_str());
    Serial.println(error);
    if (errorMessage != nullptr) *errorMessage = error;
    return false;
  }

  String validationError;
  if (!validateDeviceConfig(doc, validationError)) {
    Serial.println(validationError);
    if (errorMessage != nullptr) *errorMessage = validationError;
    return false;
  }

  applyDeviceConfig(doc);
  if (errorMessage != nullptr) *errorMessage = "";
  Serial.printf("Loaded config: id=%s, ssid=%s\n", deviceId.c_str(), ssid.c_str());
  return true;
}

bool stageConfigDocument(JsonDocument &doc, bool &hadPreviousConfig, String &errorMessage)
{
  if (measureJsonPretty(doc) + 1 > CONFIG_FILE_MAX_SIZE) {
    errorMessage = "Formatted config JSON is too large";
    return false;
  }

  LittleFS.remove(CONFIG_TEMP_FILE);
  LittleFS.remove(CONFIG_BACKUP_FILE);

  File file = LittleFS.open(CONFIG_TEMP_FILE, "w");
  if (!file) {
    errorMessage = "Unable to create temporary config file";
    return false;
  }

  const size_t written = serializeJsonPretty(doc, file);
  file.println();
  file.close();
  if (!written) {
    LittleFS.remove(CONFIG_TEMP_FILE);
    errorMessage = "Unable to serialize temporary config file";
    return false;
  }

  hadPreviousConfig = LittleFS.exists(CONFIG_FILE);
  if (hadPreviousConfig && !LittleFS.rename(CONFIG_FILE, CONFIG_BACKUP_FILE)) {
    LittleFS.remove(CONFIG_TEMP_FILE);
    errorMessage = "Unable to back up current config file";
    return false;
  }

  if (!LittleFS.rename(CONFIG_TEMP_FILE, CONFIG_FILE)) {
    if (hadPreviousConfig) LittleFS.rename(CONFIG_BACKUP_FILE, CONFIG_FILE);
    LittleFS.remove(CONFIG_TEMP_FILE);
    errorMessage = "Unable to replace config file";
    return false;
  }

  errorMessage = "";
  return true;
}

void finishStagedConfig(bool keepNewConfig, bool hadPreviousConfig)
{
  if (!keepNewConfig) {
    LittleFS.remove(CONFIG_FILE);
    if (hadPreviousConfig) LittleFS.rename(CONFIG_BACKUP_FILE, CONFIG_FILE);
  }
  LittleFS.remove(CONFIG_TEMP_FILE);
  LittleFS.remove(CONFIG_BACKUP_FILE);
}

bool saveDeviceConfig()
{
  DynamicJsonDocument doc(CONFIG_JSON_CAPACITY);
  if (LittleFS.exists(CONFIG_FILE)) {
    File file = LittleFS.open(CONFIG_FILE, "r");
    if (file && file.size() <= CONFIG_FILE_MAX_SIZE) {
      auto err = deserializeJson(doc, file);
      if (err || !doc.is<JsonObject>()) {
        Serial.printf("Failed to parse %s before saving; rebuilding config\n", CONFIG_FILE);
        doc.clear();
      }
    }
    if (file) file.close();
  }

  doc["id"] = deviceId;
  JsonObject wifi = doc["wifi"].to<JsonObject>();
  wifi["ssid"] = ssid;
  wifi["password"] = password;

  bool hadPreviousConfig = false;
  String errorMessage;
  if (!stageConfigDocument(doc, hadPreviousConfig, errorMessage)) {
    Serial.println("Failed to save config: " + errorMessage);
    return false;
  }
  finishStagedConfig(true, hadPreviousConfig);
  return true;
}

void initEspNow()
{
  if (esp_now_init() != 0) {
    Serial.println("ESP-NOW init failed");
    return;
  }

  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_recv_cb(onEspNowRecv);
  Serial.printf("ESP-NOW ready on channel %d\n", WiFi.channel());
}

bool validateCommandChecksum(JsonDocument &doc, String &providedChecksum, String &calculatedChecksum)
{
  providedChecksum = doc["chk"] | "";
  if (providedChecksum.length() == 0) {
    calculatedChecksum = "";
    return false;
  }

  calculatedChecksum = commandChecksum(doc);
  return providedChecksum.equalsIgnoreCase(calculatedChecksum);
}

void onEspNowRecv(uint8_t *mac_addr, uint8_t *data, uint8_t len)
{
  if (espNowMessagePending || data == nullptr || len == 0 || len > ESPNOW_MAX_PAYLOAD) {
    return;
  }

  memcpy(espNowSenderMac, mac_addr, sizeof(espNowSenderMac));
  memcpy(espNowPayloadBuffer, data, len);
  espNowPayloadBuffer[len] = '\0';
  espNowPayloadLen = len;
  espNowMessagePending = true;
}

void loopProcessEspNow()
{
  if (!espNowMessagePending) {
    return;
  }

  char payload[ESPNOW_MAX_PAYLOAD + 1] = {0};
  uint8_t senderMac[6] = {0};
  uint8_t payloadLen = espNowPayloadLen;
  memcpy(payload, espNowPayloadBuffer, payloadLen + 1);
  memcpy(senderMac, espNowSenderMac, sizeof(senderMac));
  espNowMessagePending = false;

  lastEspNowDebugMsg = String(payload);

  DynamicJsonDocument doc(512);
  auto err = deserializeJson(doc, static_cast<const char *>(payload));
  if (err) {
    Serial.printf("ESP-NOW JSON parse failed: %s\n", err.c_str());
    return;
  }

  String uid = doc["uid"] | "";
  String senderId = doc["id"] | "";
  String targetId = doc["to"] | "";
  String cmd = doc["cmd"] | "";
  String providedChecksum;
  String calculatedChecksum;

  Serial.printf(
    "ESP-NOW rx from %s [%02X:%02X:%02X:%02X:%02X:%02X], uid=%s, to=%s, cmd=%s\n",
    senderId.c_str(),
    senderMac[0], senderMac[1], senderMac[2], senderMac[3], senderMac[4], senderMac[5],
    uid.c_str(),
    targetId.c_str(),
    cmd.c_str());

  if (uid.length() == 0) {
    Serial.println("ESP-NOW command ignored: missing uid");
    return;
  }

  if (!validateCommandChecksum(doc, providedChecksum, calculatedChecksum)) {
    if (providedChecksum.length() == 0) {
      Serial.println("ESP-NOW command ignored: missing chk");
    } else if (calculatedChecksum.length() == 0) {
      Serial.println("ESP-NOW command ignored: checksum canonicalization failed");
    } else {
      Serial.printf(
        "ESP-NOW command ignored: invalid chk provided=%s calculated=%s\n",
        providedChecksum.c_str(),
        calculatedChecksum.c_str());
    }
    return;
  }

  if (!shouldHandleEspNowCommand(targetId)) {
    Serial.printf("ESP-NOW command ignored: target mismatch (%s)\n", targetId.c_str());
    return;
  }

  if (isDuplicateCommandUid(uid)) {
    Serial.printf("ESP-NOW command ignored: duplicate uid=%s\n", uid.c_str());
    return;
  }

  rememberCommandUid(uid);
  executePowerCommand(cmd);
}

bool isDuplicateCommandUid(const String &uid)
{
  for (size_t i = 0; i < RECENT_UID_COUNT; ++i) {
    if (recentCommandUids[i] == uid) {
      return true;
    }
  }
  return false;
}

void rememberCommandUid(const String &uid)
{
  recentCommandUids[recentCommandUidIndex] = uid;
  recentCommandUidIndex = (recentCommandUidIndex + 1) % RECENT_UID_COUNT;
}

bool shouldHandleEspNowCommand(const String &targetId)
{
  return targetId.equalsIgnoreCase("all") || targetId.equalsIgnoreCase(deviceId);
}

void executePowerAction(unsigned long durationMs)
{
  Serial.printf("Executing power action for %lu ms\n", durationMs);
  digitalWrite(PIN_PWR, HIGH);
  digitalWrite(PIN_LED, LOW);
  delay(durationMs);
  digitalWrite(PIN_PWR, LOW);
  digitalWrite(PIN_LED, HIGH);
}

void executePowerCommand(const String &cmd)
{
  if (cmd == "power") {
    executePowerAction(POWER_PRESS_DURATION_MS);
    return;
  }

  if (cmd == "force") {
    executePowerAction(FORCE_POWER_PRESS_DURATION_MS);
    return;
  }

  Serial.printf("ESP-NOW command ignored: unsupported cmd=%s\n", cmd.c_str());
}

String readFile(const char *path)
{
  Serial.printf("Reading file: %s\n", path);
  File file = LittleFS.open(path, "r");
  if (!file)
  {
    Serial.println("Failed to open file for reading");
    return "";
  }
  Serial.print("Read from file: ");
  String content = file.readString();
  Serial.println(content);
  file.close();
  return content;
}

void initWebServer()
{
  webServer.on("/", webRoot);
  webServer.on("/vue.min.js", webVueJs);
  webServer.on("/axios.min.js", webAxiosJs);
  webServer.on("/status", webStatus);
  webServer.on("/deviceInfo", webDeviceInfo);
  webServer.on("/version", webVersion);
  webServer.on("/click", webMockClick);
  webServer.on("/reboot", webReboot);
  webServer.on("/wifiInfo", webWifiInfo);
  webServer.on("/configFile", HTTP_GET, webConfigFileGet);
  webServer.on("/configFile", HTTP_POST, webConfigFileSave);

  webServer.on("/provision", HTTP_GET, webProvision);
  webServer.on("/scan", HTTP_GET, webScanNetworks);
  webServer.on("/saveWifi", HTTP_POST, webSaveWifi);
  webServer.onNotFound(webNotFound);
  updateServer.setup(&webServer);
  webServer.begin();
  Serial.println("webServer started");
}

void webRoot()
{
  if (provisioningMode) {
    webProvision();
    return;
  }
  File file = LittleFS.open("/index.html", "r");
  webServer.streamFile(file, "text/html; charset=utf-8");
  file.close();
}

void webProvision()
{
  // Simple provisioning page: list networks via JS (uses /scan) and POST to /saveWifi
  const char* page = R"HTML(<!DOCTYPE html>
<html>
  <head>
    <meta charset='utf-8'/>
    <meta name='viewport' content='width=device-width,initial-scale=1'/>
    <title>Provision WiFi</title>
    <style>body{font-family:Arial,Helvetica,sans-serif;padding:12px;}h2{color:#E64A19;}input{width:100%;padding:8px;margin:6px 0;}button{padding:10px 14px;background:#4CAF50;color:#fff;border:none;border-radius:6px}</style>
  </head>
  <body>
    <h2>Configure WiFi</h2>
    <div id="networks"><em>Scanning for networks...</em></div>
    <form id="frm" method="post" action="/saveWifi">
      <label>SSID</label>
      <input id="ssid" name="ssid" required />
      <label>Password</label>
      <input id="pwd" name="password" type="password" />
      <div style="margin-top:10px"><button type="submit">Save and Reboot</button></div>
    </form>
    <script>
      function scan(){
        fetch('/scan').then(r=>r.json()).then(list=>{
          const container = document.getElementById('networks');
          container.innerHTML = '';
          list.forEach(function(n){
            const d = document.createElement('div');
            const a = document.createElement('a');
            a.href = '#';
            a.textContent = n.ssid + ' (' + n.rssi + ')';
            a.onclick = function(){ document.getElementById('ssid').value = n.ssid; return false; };
            d.appendChild(a);
            container.appendChild(d);
          });
        }).catch(function(e){ document.getElementById('networks').innerText = 'Scan failed'; });
      }
      window.onload = scan;
    </script>
  </body>
</html>)HTML";

  webServer.send(200, "text/html; charset=utf-8", page);
}

void webScanNetworks()
{
  int n = WiFi.scanNetworks();
  String out = "[";
  for (int i = 0; i < n; ++i) {
    if (i) out += ",";
    String s = WiFi.SSID(i);
    int r = WiFi.RSSI(i);
    out += "{\"ssid\":\"" + s + "\", \"rssi\":\"" + String(r) + "\"}";
  }
  out += "]";
  webServer.send(200, "application/json; charset=utf-8", out);
}

void webSaveWifi()
{
  // POST handler: expects form fields 'ssid' and 'password'
  if (webServer.method() != HTTP_POST) {
    webServer.send(405, "text/plain", "Method Not Allowed");
    return;
  }
  String s = webServer.arg("ssid");
  String p = webServer.arg("password");
  if (s.length() == 0) {
    webServer.send(400, "text/plain", "ssid required");
    return;
  }
  ssid = s;
  password = p;
  if (!saveDeviceConfig()) {
    webServer.send(500, "text/plain", "Failed to save WiFi settings");
    return;
  }
  webServer.send(200, "text/plain", "Saved, rebooting...");
  delay(500);
  ESP.restart();
}

void webNotFound()
{
  webServer.send(404, "text/html; charset=utf-8", "404");
}

void webVueJs()
{
  File file = LittleFS.open("/vue.min.js.gz", "r");
  webServer.streamFile(file, "application/javascript");
  file.close();
}

void webAxiosJs()
{
  File file = LittleFS.open("/axios.min.js.gz", "r");
  webServer.streamFile(file, "application/javascript");
  file.close();
}

void webStatus()
{
  int rssi = WiFi.RSSI();
  int freeHeap = ESP.getFreeHeap() / 1024;
  long upTime = (millis() - sysBootTime) / 1000; // 系统启动后累计运行时长，单位秒
  int channel = WiFi.channel();
  powerState = digitalRead(PIN_STATUS) == 1 ? "ON" : "OFF";
  DynamicJsonDocument doc(768);
  doc["ip"] = WiFi.localIP().toString();
  doc["rssi"] = String(rssi) + " dBm";
  doc["clientId"] = clientId;
  doc["freeHeap"] = String(freeHeap) + " KB";
  doc["upTime"] = upTime;
  doc["powerState"] = powerState;
  doc["channel"] = String(channel);
  if (lastEspNowDebugMsg.length() == 0) {
    doc["debugMsg"] = nullptr;
  } else {
    doc["debugMsg"] = lastEspNowDebugMsg;
  }

  String response;
  serializeJson(doc, response);
  webServer.send(200, "application/json; charset=utf-8", response);
}

void webDeviceInfo()
{
  uint32_t chipId = ESP.getChipId();
  //uint8_t bootVersion = ESP.getBootVersion();
  String coreVersion = ESP.getCoreVersion();
  ESP.getSdkVersion();
  uint8_t cpuFreq = ESP.getCpuFreqMHz();
  uint32_t flashChipId = ESP.getFlashChipId();
  uint32_t flashChipSize = ESP.getFlashChipRealSize() / 1024;
  uint32_t sketchSize = ESP.getSketchSize() / 1024;
  //uint32_t freeSketchSize = ESP.getFreeSketchSpace() / 1024;
  float sketchPecent = ESP.getSketchSize() * 100 / 1044464.0;
  String sketchMD5 = ESP.getSketchMD5();
  sprintf(msgBuffer, "{\"chipId\": \"0x%02X\", \"cpuFreq\": \"%d MHz\", \"flashChipId\": \"0x%02X\", \"flashChipSize\": \"%d KB\", \"sketchSize\": \"%d KB\", \"sketchPecent\": \"%0.1f %%\", \"sketchMD5\": \"%s\", \"macAddr\": \"%s\"}"
  , chipId, cpuFreq, flashChipId, flashChipSize, sketchSize, sketchPecent, sketchMD5.c_str(), WiFi.macAddress().c_str());
  webServer.send(200, "application/json; charset=utf-8", msgBuffer);
}

void webVersion()
{
  sprintf(msgBuffer, "{\"firmware\": \"%s\", \"filesystem\": \"%s\", \"buildDate\": \"%s\", \"buildTime\": \"%s\"}", firmwareVersion.c_str(), filesystemVersion.c_str(), __DATE__, __TIME__);
  webServer.send(200, "application/json; charset=utf-8", msgBuffer);
}

void webMockClick()
{
  int duration = 500;
  if (webServer.hasArg("duration")) {
    duration = webServer.arg("duration").toInt();
    if (duration < 100) duration = 100;
    if (duration > 15000) duration = 15000;
  }
  webServer.send(200, "text/html; charset=utf-8", "OK");
  executePowerAction(duration);
}

void webReboot()
{
  webServer.send(200, "application/json; charset=utf-8", "{\"ok\":true,\"restarting\":true}");
  delay(300);
  ESP.restart();
}

void webWifiInfo()
{
  String currentSsid = WiFi.SSID();
  sprintf(msgBuffer, "{\"id\": \"%s\", \"ssid\": \"%s\", \"ip\": \"%s\", \"mac\": \"%s\"}",
    deviceId.c_str(), currentSsid.c_str(), WiFi.localIP().toString().c_str(), WiFi.macAddress().c_str());
  webServer.send(200, "application/json; charset=utf-8", msgBuffer);
}

void webSendJsonError(int statusCode, const String &message)
{
  DynamicJsonDocument doc(384);
  doc["ok"] = false;
  doc["error"] = message;
  String response;
  serializeJson(doc, response);
  webServer.send(statusCode, "application/json; charset=utf-8", response);
}

void webConfigFileGet()
{
  if (!LittleFS.exists(CONFIG_FILE) && !saveDeviceConfig()) {
    webSendJsonError(500, "Unable to create config file");
    return;
  }

  File file = LittleFS.open(CONFIG_FILE, "r");
  if (!file) {
    webSendJsonError(500, "Unable to read config file");
    return;
  }
  if (file.size() > CONFIG_FILE_MAX_SIZE) {
    file.close();
    webSendJsonError(413, "Config file is too large");
    return;
  }

  String content = file.readString();
  file.close();
  webServer.sendHeader("Cache-Control", "no-store");
  webServer.send(200, "application/json; charset=utf-8", content);
}

void webConfigFileSave()
{
  const String body = webServer.arg("plain");
  if (body.length() == 0) {
    webSendJsonError(400, "Config JSON body is empty");
    return;
  }
  if (body.length() > CONFIG_FILE_MAX_SIZE) {
    webSendJsonError(413, "Config JSON is too large");
    return;
  }

  DynamicJsonDocument doc(CONFIG_JSON_CAPACITY);
  const DeserializationError error = deserializeJson(doc, body);
  if (error) {
    webSendJsonError(400, "Invalid config JSON: " + String(error.c_str()));
    return;
  }

  String validationError;
  if (!validateDeviceConfig(doc, validationError)) {
    webSendJsonError(400, validationError);
    return;
  }

  const String oldDeviceId = deviceId;
  const String oldSsid = ssid;
  const String oldPassword = password;

  bool hadPreviousConfig = false;
  String stageError;
  if (!stageConfigDocument(doc, hadPreviousConfig, stageError)) {
    webSendJsonError(500, stageError);
    return;
  }

  String loadError;
  if (!loadDeviceConfig(false, &loadError)) {
    finishStagedConfig(false, hadPreviousConfig);
    String restoreError;
    loadDeviceConfig(true, &restoreError);
    webSendJsonError(500, "Saved config could not be loaded: " + loadError);
    return;
  }

  finishStagedConfig(true, hadPreviousConfig);
  const bool wifiRestartRequired = ssid != oldSsid || password != oldPassword;
  const bool deviceRestartRecommended = deviceId != oldDeviceId;

  DynamicJsonDocument responseDoc(384);
  responseDoc["ok"] = true;
  responseDoc["saved"] = true;
  responseDoc["hotReloaded"] = true;
  responseDoc["wifiRestartRequired"] = wifiRestartRequired;
  responseDoc["deviceRestartRecommended"] = deviceRestartRecommended;
  responseDoc["file"] = CONFIG_FILE;
  String response;
  serializeJson(responseDoc, response);
  webServer.send(200, "application/json; charset=utf-8", response);
}
