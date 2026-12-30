# PCIE-Switch

PCIE-Switch is an ESP8266-based remote PC power controller built with PlatformIO. It provides a small web UI, Wi-Fi provisioning, OTA update support, and ESP-NOW command reception for remote power actions.

## Features

- Remote power button control through HTTP endpoints and web UI
- Background Wi-Fi recovery and temporary setup AP via [EasyWiFi](lib/EasyWiFi/README.md)
- Device configuration stored in LittleFS
- Advance page with browser/device-side JSON validation and atomic `/config.json` editing
- OTA firmware update support
- ESP-NOW command receiver with target filtering and UID deduplication

## Configuration

The device reads its runtime configuration from `/config.json` in LittleFS. The initial file is provided at [data/config.json](data/config.json).

Example:

```json
{
  "id": "PCIE-SW-01",
  "wifi": {
    "ssid": "YOUR_WIFI_SSID",
    "password": "YOUR_WIFI_PASSWORD"
  }
}
```

- `id`: device ID used for ESP-NOW target matching
- `wifi.ssid`: Wi-Fi network name
- `wifi.password`: Wi-Fi password

The web UI exposes the file editor under the **Advance** tab. It supports:

- Live JSON syntax and supported-field validation
- Check and pretty-format
- Reload from LittleFS
- Atomic save with automatic rollback if the new file cannot be loaded
- Hot-loading of supported values
- Device restart when Wi-Fi or identity changes require it

The backing endpoints are:

- `GET /configFile`: read `/config.json`
- `POST /configFile`: validate, save, and hot-load the JSON request body
- `POST /reboot`: restart the device

## Wi-Fi recovery

With a saved SSID the controller connects immediately and retries every 30 seconds, allowing 15 seconds per attempt. After 3 minutes offline it also starts the setup AP. A dropped connection follows the same policy. Local button and serial maintenance processing continue during retries.

Without an SSID the setup AP starts immediately and stays available. Connect to `<device-id>-Setup-XX:XX` and open `http://192.168.4.1/`. The AP is open by default. Anyone in range can submit new Wi-Fi settings. Only provisioning routes are available through the AP. To set a per-device password, call `wifi.setAP(name, password)` before `wifi.begin()` in the firmware.

After the station obtains an IPv4 address, the controller closes the AP and starts its normal Web UI, mDNS and OTA services. With a saved SSID, one hour of inactivity in offline provisioning mode triggers a restart. Opening the setup page, scanning networks, editing the form or submitting settings resets this timer.

The project includes a local copy of EasyWiFi under `lib/EasyWiFi/`. Firmware updates to this logic do not require a filesystem upload.

## ESP-NOW Commands

The firmware accepts JSON payloads like this:

```json
{
  "id": "sender-id",
  "uid": "command-uuid",
  "to": "PCIE-SW-01",
  "cmd": "power",
  "dat": {},
  "bat": 86,
  "chk": "..."
}
```

Rules:

- Commands are executed only when `to` matches the local device `id` or `all`
- Repeated `uid` values are ignored
- `cmd = power` performs a short power-button press
- `cmd = force` performs a long press for forced shutdown

## Build

```bash
platformio run --environment esp12e
```

Build LittleFS image:

```bash
platformio run --target buildfs --environment esp12e
```

## Upload

Serial upload:

```bash
platformio run --target upload --environment esp12e
```

Filesystem upload:

```bash
platformio run --target uploadfs
```

OTA upload can be configured with the `esp12e-ota` environment in [platformio.ini](platformio.ini).
