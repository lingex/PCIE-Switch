# EasyWiFi

适用于 ESP8266 和 ESP32 Arduino 的 WiFi 连接管理库。复制 `library.json` 和 `src/` 到 PlatformIO 项目的 `lib/EasyWiFi/`，或使用本地依赖 `EasyWiFi=symlink://../EasyWiFi`。参见 [Basic 示例](examples/Basic/Basic.ino)。

应用负责读取和保存凭据、提供配网页面、管理网络服务。库接管 WiFi 模式与重试，关闭 SDK 自动重连和 WiFi 配置持久化。每台设备使用一个实例，在 `setup()` 中配置并调用一次 `begin()`，在主循环持续调用 `loop()`。

```cpp
#include <EasyWiFi.h>

EasyWiFi wifi;

void setup() {
  wifi.setHostname("MyDevice");
  wifi.begin("YOUR_SSID", "YOUR_PASSWORD");
}

void loop() {
  wifi.loop();
}
```

## 默认策略

| 接口 | 默认值（毫秒） | 行为 |
| --- | ---: | --- |
| `setConnectTimeout` | 15000 | 一次连接等待获取 IP 的上限 |
| `setRetryInterval` | 30000 | 两次连接开始的间隔，上次结束后才会发起下次连接 |
| `setApFallbackDelay` | 180000 | 持续离线后开启 AP+STA，期间继续重连 |
| `setApIdleTimeout` | 3600000 | 已配置设备进入配网后持续离线且无操作，调用 `ESP.restart()`。设为 0 禁用重启 |

- SSID 为空时立即开启 AP，不尝试连接，也不触发空闲重启。热点启动失败时按重试间隔重试。
- 默认热点名由主机名前 20 字节（未配置时为 ESP）、`-Setup-` 和 MAC 地址末两组组成。默认开放，建议通过 `setAP(name, password)` 设置设备专属密码。热点名不超过 32 字节，密码使用 8 至 63 个 ASCII 字符。
- 在实际配网操作时调用 `noteActivity()` 延长空闲期限。仅连接热点不会重置计时。不要在定时轮询中调用。
- 成功获取局域网 IPv4 地址后立即关闭 AP，恢复 STA 模式。正常工作中掉线会立即尝试重连，并重新计算离线时间。

## 服务回调

在 `begin()` 前注册回调。回调在调用者线程内执行，无配置时 `onAPStarted` 可在 `begin()` 内触发。

| 回调 | 应用操作 |
| --- | --- |
| `onAPStarted` | 启动配网服务，只允许访问配网接口 |
| `onAPStopped` | 停止配网服务，随后触发 `onConnected` |
| `onConnected` | 启动或恢复 Web、OTA、MQTT 等服务 |
| `onDisconnected` | 停止依赖局域网的服务 |

主循环可用 `isConnected()` 和 `isAPActive()` 判断当前服务状态。保存新凭据后由应用重启并重新读取配置。

## 主机测试

在库根目录使用 C++17 编译器运行模拟时钟和 WiFi 测试。无需连接开发板。

```sh
g++ -std=c++17 -DESP8266 -Itest/host -Isrc src/EasyWiFi.cpp test/host/recovery.cpp -o recovery
./recovery
```
