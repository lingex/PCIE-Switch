# PCIE-Switch

PCIE-Switch is an ESP8266-based remote PC power controller built with PlatformIO. It provides a small web UI, Wi-Fi provisioning, OTA update support, and ESP-NOW command reception for remote power actions.

## Features

- Remote power button control through HTTP endpoints and web UI
- Wi-Fi provisioning mode when no valid Wi-Fi config is available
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
