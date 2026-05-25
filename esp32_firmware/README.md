# APP045 — ESP32 Firebase Telemetry Firmware

## Firmware Overview

Replaces all Supabase REST API code with Firebase Realtime Database REST API. Flash this to your ESP32 to bridge SAMD21 telemetry → Firebase RTDB → Dashboard.

## Hardware Setup

| Pin | Function |
|-----|----------|
| GPIO17 (TX2) | UART TX → SAMD21 RX |
| GPIO16 (RX2) | UART RX → SAMD21 TX |

## Configuration (edit in firmware)

```cpp
// WiFi credentials
const char* WIFI_SSID     = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";

// Firebase RTDB
const char* FIREBASE_DB_URL = "https://healthmoniter-45d7e-default-rtdb.firebaseio.com/";
const char* FIREBASE_SECRET = "YOUR_FIREBASE_DATABASE_SECRET";

// Device ID (per ESP32 unit)
const char* DEVICE_ID = "device_01";
```

## Firebase Database Secret

1. Go to Firebase Console → Project Settings → Service Accounts
2. Click "Generate new private key"
3. The JSON contains `database_secret` — use that value

## UART Protocol (SAMD21 → ESP32)

The ESP32 listens on UART2 for telemetry frames from SAMD21.

**Expected format (space-separated, newline terminated):**
```
X Y Z JERK SMOOTH VIB TQ MODE STAGE SEISMIC VVEL TS
```

**Example frame:**
```
1.234 2.345 3.456 0.89 0.95 120 2.3 ACCEL ACCEL 3.2 0.45 1700000123
```

**Fields:**
| Field | Type | Description |
|-------|------|-------------|
| X, Y, Z | float | Accelerometer vectors |
| JERK | float | Jerk magnitude |
| SMOOTH | float | Smoothness (0–1, multiplied by 1000) |
| VIB | int | Vibration index |
| TQ | float | Isolation Forest anomaly score (0–10) |
| MODE | string | Operating mode: IDLE, START, ACCEL, STEADY, DECEL, STOP, OSC, RESONANCE, SEISMIC |
| STAGE | string | Stage engine state |
| SEISMIC | float | Seismic score |
| VVEL | float | Virtual velocity |
| TS | unsigned long | Unix timestamp (ms) |

## Firebase Paths Written

| Path | Method | Interval | Description |
|------|--------|----------|-------------|
| `telemetry/frame_<ms>` | POST (firebasePush) | 100ms | Live telemetry frames |
| `burst/` | POST (firebasePush) | On burst trigger | Burst event frames |
| `heartbeat/<device_id>` | PUT (firebaseSet) | 5s | Device heartbeat |
| `events/` | POST (firebasePush) | On E-Stop | Safety events |
| `hw_status` | PUT (firebaseSet) | On connect | Device online status |
| `commands/estop_ack` | PUT (firebaseSet) | On E-Stop triggered | E-Stop acknowledgement |

## E-Stop Flow

1. Dashboard writes `{ requested: true }` to `commands/estop`
2. ESP32 polls `commands/estop` every loop iteration
3. ESP32 detects request → calls `triggerLocalEstop()`
4. ESP32 uploads to `events/ESTOP` (for dashboard event log)
5. ESP32 writes `{ acknowledged: true }` to `commands/estop_ack`
6. Dashboard shows "E-Stop request acknowledged"

## Debug Flags

All debug output is controlled by flags at the top of the file:

```cpp
#define DEBUG_FB     1  // Firebase push success/fail
#define DEBUG_WIFI   1  // WiFi reconnect events
#define DEBUG_HB     1  // Heartbeat sent events
#define DEBUG_BURST  1  // Burst upload events
#define DEBUG_ESTOP  1  // E-stop event uploads
#define DEBUG_FRAME  0  // Per-frame UART parsing (verbose)
#define DEBUG_SERIAL 1  // General debug prints
```

Set to `0` to silence all debug output.

## Arduino IDE Setup

1. Install board: **File → Preferences → Additional Boards URLs:**
   ```
   https://dl.espressif.com/dl/esp32.json
   ```
2. Tools → Board → ESP32 Dev Module
3. Tools → Partition Scheme → Huge APP
4. Sketchbook location: `esp32_firmware/` folder
5. The `.ino` file is your main sketch

## Required Libraries (Arduino Library Manager)

| Library | Version | Purpose |
|---------|---------|---------|
| WiFi (built-in) | — | WiFi connectivity |
| HTTPClient (built-in) | — | Firebase REST API |
| WiFiClientSecure (built-in) | — | HTTPS TLS |
| ArduinoJson | 6.x+ | JSON serialization |

Install ArduinoJson via: **Sketch → Include Library → Manage Libraries → ArduinoJson**

## Serial Monitor

Set baud rate: **115200 baud**

Expected startup output:
```
╔══════════════════════════════════════════╗
║  APP045 — ESP32 Firebase Telemetry Bridge ║
║  Firebase RTDB: healthmoniter-45d7e       ║
╚══════════════════════════════════════════╝
[UART] SAMD21 communication on TX=17 RX=16 @ 115200 baud
[WIFI] Connecting to SSID: YOUR_SSID ...
[WIFI] Connected! IP: 192.168.x.x
[SETUP] Complete — starting main loop
[FB] POST telemetry/frame_12345 → 200 OK
[HB] Sent #1 — RSSI=-45
```

## Troubleshooting

**"Not connected to WiFi" repeatedly:**
- Verify `WIFI_SSID` and `WIFI_PASSWORD` are correct
- Move ESP32 closer to router
- Check WiFi is 2.4GHz (ESP32 does not support 5GHz)

**Firebase push always returns ERROR:**
- Verify `FIREBASE_DB_URL` is exactly `https://healthmoniter-45d7e-default-rtdb.firebaseio.com/`
- Verify `FIREBASE_SECRET` is the database secret (not the web API key)
- Check Firebase Console → Realtime Database → Rules allow write

**Dashboard shows "ESP32 disconnected":**
- Check `FIREBASE_SECRET` is valid
- Verify ESP32 is connected to WiFi
- Check Serial monitor for `[FB] POST` success messages
- Confirm ESP32 and dashboard are using the same Firebase project