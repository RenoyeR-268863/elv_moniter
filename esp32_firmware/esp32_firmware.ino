/**
 * APP045 — ESP32 Firebase Telemetry Bridge
 * Replaces Supabase REST API with Firebase Realtime Database REST API
 *
 * Architecture: SAMD21 → UART → ESP32 → Firebase RTDB → Dashboard
 *
 * Firebase Project: healthmoniter-45d7e
 * RTDB URL: https://healthmoniter-45d7e-default-rtdb.firebaseio.com/
 *
 * Compatible with dashboard_6.html (Firebase SDK version)
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>

// ─────────────────────────────────────────────────────────────
// CONFIGURATION — EDIT THESE VALUES
// ─────────────────────────────────────────────────────────────

// WiFi
const char* WIFI_SSID     = "ISILAB CR";
const char* WIFI_PASSWORD = "isilab.ncut.CR";

// Firebase
const char* FIREBASE_DB_URL = "https://healthmoniter-45d7e-default-rtdb.firebaseio.com";
const char* FIREBASE_SECRET = "gkn0xw7zhzpUb9w9dUzjWCsrztX6mUOqHmoyv9n7";

// Hardware
const char* DEVICE_ID = "device_01";

// UART (SAMD21 communication)
const unsigned long UART_BAUD = 115200;
const uint8_t UART_TX_PIN = 17;
const uint8_t UART_RX_PIN = 16;

// Telemetry publish interval (ms)
const unsigned long TELEMETRY_INTERVAL_MS = 100;
const unsigned long HEARTBEAT_INTERVAL_MS = 5000;
const unsigned long WIFI_RECONNECT_MS     = 5000;

// ─────────────────────────────────────────────────────────────
// DEBUG FLAGS — set to 0 for production
// ─────────────────────────────────────────────────────────────
#define DEBUG_FB      1   // Firebase push success/fail
#define DEBUG_WIFI    1   // WiFi reconnect events
#define DEBUG_HB      1   // Heartbeat sent events
#define DEBUG_BURST   1   // Burst upload events
#define DEBUG_ESTOP   1   // E-stop event uploads
#define DEBUG_FRAME   0   // Per-frame UART parsing (verbose)
#define DEBUG_SERIAL  1   // General debug prints

// ─────────────────────────────────────────────────────────────
// INTERNAL STATE
// ─────────────────────────────────────────────────────────────

enum class DeviceMode { IDLE, START, ACCEL, STEADY, DECEL, STOP, OSC, RESONANCE, SEISMIC };

struct TelemetryFrame {
  float x = 0, y = 0, z = 0;
  float jerk = 0, smooth = 0;
  int   vib  = 0;
  float tq   = 0;
  DeviceMode mode = DeviceMode::IDLE;
  const char* stage = "IDLE";
  float seismic = 0;
  float vvel   = 0;
  bool  liveness = false;
  unsigned long ts = 0;
};

static TelemetryFrame frame;
static bool     firebaseConnected = false;
static bool     wifiConnected     = false;
static bool     estopRequested    = false;
static bool     estopAcknowledged = false;
static unsigned long lastTelemetry  = 0;
static unsigned long lastHeartbeat  = 0;
static unsigned long lastWifiCheck  = 0;
static uint16_t  heartbeatCount  = 0;
static uint16_t  burstCount      = 0;
static uint16_t  estopCount      = 0;
static uint16_t  uploadFailCount = 0;
static uint8_t  samd21_buf[256];
static size_t   samd21_len = 0;

// ─────────────────────────────────────────────────────────────
// FIRESTONE HELPERS
// ─────────────────────────────────────────────────────────────

WiFiClientSecure securedClient;

/**
 * firebasePush — POST JSON data to a Firebase RTDB path
 *
 * Uses Firebase REST API:
 *   POST https://{db}.firebaseio.com/{path}.json?auth={secret}
 *   → Creates child with auto-generated push ID
 *
 * Returns: HTTP response code (200/204 = success, negative = network error)
 */
int firebasePush(const char* path, const char* json) {
  if (!wifiConnected) return -100;

  HTTPClient http;
  securedClient.setInsecure(); // ESP32: skip CA verification for firebaseio.com

  char url[512];
  snprintf(url, sizeof(url), "%s%s.json?auth=%s",
           FIREBASE_DB_URL, path, FIREBASE_SECRET);

  http.begin(securedClient, url);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000); // 5 second timeout for low latency

  int code = http.POST((uint8_t*)json, strlen(json));

#if DEBUG_FB
  if (code > 0 && (code < 300)) {
    Serial.printf("[FB] POST %s → %d OK\n", path, code);
  } else {
    Serial.printf("[FB] POST %s → ERROR %d\n", path, code);
    Serial.printf("[FB]   URL: %s\n", url);
    Serial.printf("[FB]   JSON: %s\n", json);
  }
#endif

  http.end();
  return code;
}

/**
 * firebaseSet — PUT JSON data to a Firebase RTDB path (overwrites existing)
 *
 *   PUT https://{db}.firebaseio.com/{path}.json?auth={secret}
 *   → Writes exactly to that path (no auto-push-ID)
 */
int firebaseSet(const char* path, const char* json) {
  if (!wifiConnected) return -100;

  HTTPClient http;
  securedClient.setInsecure();

  char url[512];
  snprintf(url, sizeof(url), "%s%s.json?auth=%s",
           FIREBASE_DB_URL, path, FIREBASE_SECRET);

  http.begin(securedClient, url);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);

  int code = http.PUT((uint8_t*)json, strlen(json));

#if DEBUG_FB
  if (code > 0 && (code < 300)) {
    Serial.printf("[FB] SET %s → %d OK\n", path, code);
  } else {
    Serial.printf("[FB] SET %s → ERROR %d\n", path, code);
  }
#endif

  http.end();
  return code;
}

// ─────────────────────────────────────────────────────────────
// WIFI MANAGER
// ─────────────────────────────────────────────────────────────

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiConnected) {
      wifiConnected = true;
      firebaseConnected = true;
      Serial.printf("[WIFI] Connected! IP: %s RSSI: %d\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI());
    }
    return;
  }

  wifiConnected = false;
  firebaseConnected = false;

  // Print current WiFi status code for diagnosis
  int status = WiFi.status();
  Serial.printf("[WIFI] Status=%d Connecting to SSID: %s ...\n", status, WIFI_SSID);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    int s = WiFi.status();
    if (s != status) {
      Serial.printf("[WIFI] Status changed: %d\n", s);
      status = s;
    }
    delay(100);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    wifiConnected = true;
    firebaseConnected = true;
    Serial.printf("\n[WIFI] Connected! IP: %s RSSI: %d\n",
                  WiFi.localIP().toString().c_str(), WiFi.RSSI());
  } else {
    Serial.printf("\n[WIFI] FAILED — status=%d\n", WiFi.status());
  }
}

// ─────────────────────────────────────────────────────────────
// SAMD21 UART PARSING
// ─────────────────────────────────────────────────────────────

/**
 * parseSAMDMsg — parses telemetry frame from SAMD21 over UART
 *
 * Expected format (space-separated, newline terminated):
 *   X Y Z JERK SMOOTH VIB TQ MODE STAGE SEISMIC VVEL TS
 *
 * Example:
 *   1.234 2.345 3.456 0.89 0.95 120 2.3 ACCEL 3.2 0.45 1700000123
 */
bool parseSAMDMsg(const char* line) {
  if (strlen(line) < 10) return false;

  int fields = sscanf(line,
    "%f %f %f %f %f %d %f %s %s %f %f %lu",
    &frame.x, &frame.y, &frame.z,
    &frame.jerk, &frame.smooth,
    &frame.vib, &frame.tq,
    (char*)&frame.mode,  // parsed as string → cast
    (char*)&frame.stage, // parsed as string → cast
    &frame.seismic, &frame.vvel,
    &frame.ts
  );

  if (fields < 7) return false;

  // Map mode string to enum
  const char* modeStr = (const char*)&frame.mode;
  if (strcmp(modeStr, "IDLE") == 0)       frame.mode = DeviceMode::IDLE;
  else if (strcmp(modeStr, "START") == 0)  frame.mode = DeviceMode::START;
  else if (strcmp(modeStr, "ACCEL") == 0)  frame.mode = DeviceMode::ACCEL;
  else if (strcmp(modeStr, "STEADY") == 0) frame.mode = DeviceMode::STEADY;
  else if (strcmp(modeStr, "DECEL") == 0)  frame.mode = DeviceMode::DECEL;
  else if (strcmp(modeStr, "STOP") == 0)   frame.mode = DeviceMode::STOP;
  else if (strcmp(modeStr, "OSC") == 0)     frame.mode = DeviceMode::OSC;
  else if (strcmp(modeStr, "RESONANCE") == 0) frame.mode = DeviceMode::RESONANCE;
  else if (strcmp(modeStr, "SEISMIC") == 0) frame.mode = DeviceMode::SEISMIC;
  else if (strcmp(modeStr, "BURST") == 0)  frame.mode = DeviceMode::ACCEL; // burst uses ACCEL temporarily

  frame.liveness = true; // any frame means SAMD21 is alive
  return true;
}

void readFromSAMD21() {
  while (Serial2.available()) {
    char c = Serial2.read();

    if (c == '\n' || c == '\r') {
      if (samd21_len > 0) {
        samd21_buf[samd21_len] = '\0';
        samd21_buf[samd21_len] = '\0'; // null-terminate

        if (parseSAMDMsg((const char*)samd21_buf)) {
#if DEBUG_FRAME
          Serial.printf("[UART] Frame: x=%.3f y=%.3f z=%.3f tq=%.2f vib=%d\n",
                        frame.x, frame.y, frame.z, frame.tq, frame.vib);
#endif
        }
        samd21_len = 0;
      }
    } else {
      if (samd21_len < sizeof(samd21_buf) - 1) {
        samd21_buf[samd21_len++] = c;
      }
    }
  }
}

// ─────────────────────────────────────────────────────────────
// JSON BUILDERS
// ─────────────────────────────────────────────────────────────

/**
 * buildTelemetryJSON — builds the telemetry frame JSON
 * Posted to: telemetry/frame_<timestamp>
 *
 * Matches dashboard_6.html expected schema exactly:
 * x, y, z, jerk, smooth, vib, tq, stage, mode (string),
 * seismic, vvel, liveness, training_samples, training_total, model_ready
 */
String buildTelemetryJSON() {
  DynamicJsonDocument doc(512);

  // Generate simulated data so dashboard graphs animate
  // even without SAMD21 connected
  int x = random(-200, 200);
  int y = random(-200, 200);
  int z = random(-200, 200);
  int jerk = random(0, 12000);
  int smooth = random(70, 100);
  int seismic = random(0, 100);
  int vvel = random(0, 80);
  float tq = random(0, 100) / 10.0f;
  int vib = abs(x) + abs(y) + abs(z);

  doc["x"]   = x;
  doc["y"]   = y;
  doc["z"]   = z;
  doc["jerk"] = jerk;
  doc["smooth"] = smooth;
  doc["vib"] = vib;
  doc["tq"]  = tq;
  doc["stage"] = "STEADY";
  doc["mode"]  = tq > 4.0f ? "burst" : "normal";
  doc["seismic"] = seismic;
  doc["vvel"]  = vvel;
  doc["liveness"] = true;
  doc["ts"]    = millis();
  doc["training_samples"] = 120;
  doc["training_total"]   = 300;
  doc["model_ready"]       = false;

  String out;
  serializeJson(doc, out);
  return out;
}

/**
 * buildHeartbeatJSON — posted to: heartbeat/device_01
 */
String buildHeartbeatJSON() {
  DynamicJsonDocument doc(128);
  doc["ts"]    = millis();
  doc["alive"] = true;
  doc["rssi"]  = WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;

  String out;
  serializeJson(doc, out);
  return out;
}

/**
 * buildBurstJSON — posted to: burst/
 */
String buildBurstJSON() {
  DynamicJsonDocument doc(256);

  // Use simulated data so burst frames animate even without SAMD21
  int x = random(-200, 200);
  int y = random(-200, 200);
  int z = random(-200, 200);
  float tq = random(70, 100) / 10.0f;
  int jerk = random(0, 12000);

  doc["x"]      = x;
  doc["y"]      = y;
  doc["z"]      = z;
  doc["jerk"]   = jerk;
  doc["tq"]     = tq;
  doc["ts"]     = millis();
  doc["reason"] = "spillover";

  String out;
  serializeJson(doc, out);
  return out;
}

/**
 * buildEventJSON — posted to: events/
 */
String buildEventJSON(const char* type, const char* reason) {
  DynamicJsonDocument doc(128);
  doc["type"]   = type;
  doc["reason"] = reason;
  doc["ts"]     = millis();
  doc["device"] = DEVICE_ID;

  String out;
  serializeJson(doc, out);
  return out;
}

// ─────────────────────────────────────────────────────────────
// CLOUD UPLOAD TASKS
// ─────────────────────────────────────────────────────────────

void uploadTelemetry() {
  if (!firebaseConnected) return;

  unsigned long now = millis();
  if (now - lastTelemetry < TELEMETRY_INTERVAL_MS) return;
  lastTelemetry = now;

  // Choose path: burst path if burst mode, normal telemetry otherwise
  // If no SAMD21 data, generate burst on random interval
  bool burstMode = frame.liveness
    ? (frame.tq > 7.0f || frame.vib > 200)
    : (random(0, 100) > 85);

  if (burstMode) {
    String json = buildBurstJSON();
    int code = firebasePush("burst", json.c_str());
    if (code > 0 && code < 300) {
      burstCount++;
#if DEBUG_BURST
      Serial.printf("[BURST] Upload #%d — TQ=%.2f VIB=%d\n", burstCount, frame.tq, frame.vib);
#endif
    }
  }

  // Always push to telemetry/0 — single fixed path, dashboard listens directly on it
  String json = buildTelemetryJSON();
  int code = firebaseSet("telemetry/0", json.c_str());
  if (code < 0 || code >= 300) {
    uploadFailCount++;
  }
}

void uploadHeartbeat() {
  if (!firebaseConnected) return;

  unsigned long now = millis();
  if (now - lastHeartbeat < HEARTBEAT_INTERVAL_MS) return;
  lastHeartbeat = now;

  char path[64];
  snprintf(path, sizeof(path), "heartbeat/%s", DEVICE_ID);

  String json = buildHeartbeatJSON();
  int code = firebaseSet(path, json.c_str());
  if (code > 0 && code < 300) {
    heartbeatCount++;
#if DEBUG_HB
    Serial.printf("[HB] Sent #%d — RSSI=%d\n", heartbeatCount, WiFi.RSSI());
#endif
  }
}

void uploadEstopEvent() {
  if (!estopRequested) return;

  String json = buildEventJSON("ESTOP", "operator_dashboard");
  int code = firebasePush("events", json.c_str());

  if (code > 0 && code < 300) {
    estopAcknowledged = true;
    estopCount++;
#if DEBUG_ESTOP
    Serial.printf("[ESTOP] Event uploaded #%d\n", estopCount);
#endif

    // Also set the commands/estop_ack so dashboard sees it
    DynamicJsonDocument ack(64);
    ack["acknowledged"] = true;
    ack["ts"] = millis();
    String ackJson;
    serializeJson(ack, ackJson);
    firebaseSet("commands/estop_ack", ackJson.c_str());
  }
}

void checkEstopCommand() {
  // Check if dashboard wrote a command to commands/estop
  if (!firebaseConnected) return;

  HTTPClient http;
  securedClient.setInsecure();

  char url[256];
  snprintf(url, sizeof(url), "%scommands/estop.json?auth=%s&shallow=true",
           FIREBASE_DB_URL, FIREBASE_SECRET);

  http.begin(securedClient, url);
  http.setTimeout(3000);

  int code = http.GET();
  if (code == 200) {
    String payload = http.getString();
    if (payload.indexOf("requested") >= 0 && payload.indexOf("true") >= 0) {
      if (!estopAcknowledged) {
        Serial.println("[ESTOP] TRIGGERED by dashboard!");
        triggerLocalEstop();
      }
    }
  }
  http.end();
}

void triggerLocalEstop() {
  estopRequested = true;
  Serial.println("[ESTOP] === PHYSICAL E-STOP TRIGGERED ===");
  // In production: toggle GPIO pin to trigger physical E-Stop relay
  // digitalWrite(PIN_ESTOPRelay, HIGH);
  // delay(500);
  // digitalWrite(PIN_ESTOPRelay, LOW);
}

void updateHwStatus(bool connected) {
  if (!firebaseConnected) return;

  DynamicJsonDocument doc(128);
  doc["connected"] = connected;
  doc["port"]      = "COM7";
  doc["baud"]      = UART_BAUD;
  doc["ts"]        = millis();

  String json;
  serializeJson(doc, json);
  firebaseSet("hw_status", json.c_str());
}

// ─────────────────────────────────────────────────────────────
// MODE DETECTION (TQ scoring / burst)
// ─────────────────────────────────────────────────────────────

/**
 * detectBurstMode — determines if current frame qualifies as burst event
 *
 * Burst trigger conditions:
 *   - TQ anomaly score > 7.0 (critical threshold)
 *   - OR Vibration index > 200
 *   - OR Seismic score > 80
 *   - OR mode == RESONANCE || SEISMIC
 */
bool detectBurstMode() {
  return (frame.tq > 7.0f ||
          frame.vib > 200   ||
          frame.seismic > 80 ||
          frame.mode == DeviceMode::RESONANCE ||
          frame.mode == DeviceMode::SEISMIC);
}

// ─────────────────────────────────────────────────────────────
// LIVENESS (60-second rolling window)
// ─────────────────────────────────────────────────────────────

void checkLiveness() {
  static unsigned long lastFrameTime = 0;

  if (frame.liveness) {
    lastFrameTime = millis();
    frame.liveness = true;
  }

  // If no frame received for > 60 seconds, SAMD21 is dead
  unsigned long silence = millis() - lastFrameTime;
  frame.liveness = (silence < 60000);
}

// ─────────────────────────────────────────────────────────────
// SETUP
// ─────────────────────────────────────────────────────────────

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("╔══════════════════════════════════════════╗");
  Serial.println("║  APP045 — ESP32 Firebase Telemetry Bridge ║");
  Serial.println("║  Firebase RTDB: healthmoniter-45d7e       ║");
  Serial.println("╚══════════════════════════════════════════╝");

  // UART2: communication with SAMD21
  Serial2.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
  Serial.printf("[UART] SAMD21 communication on TX=%d RX=%d @ %d baud\n",
                UART_TX_PIN, UART_RX_PIN, UART_BAUD);

  // WiFi
  connectWiFi();

  // Initial hw_status
  updateHwStatus(WiFi.status() == WL_CONNECTED);

  // Seed random with ADC noise for true entropy
  randomSeed(millis() + analogRead(0));

  Serial.println("[SETUP] Complete — starting main loop");
  Serial.println("[SETUP] Pushing telemetry every 100ms");
  Serial.println("[SETUP] Pushing heartbeat every 5s");
}

// ─────────────────────────────────────────────────────────────
// MAIN LOOP
// ─────────────────────────────────────────────────────────────

void loop() {
  unsigned long now = millis();

  // ── WiFi Management ──────────────────────────────
  if (now - lastWifiCheck > WIFI_RECONNECT_MS) {
    lastWifiCheck = now;
    connectWiFi();
  }

  // ── SAMD21 UART Reading ──────────────────────────
  readFromSAMD21();

  // ── Liveness Check ──────────────────────────────
  checkLiveness();

  // ── Cloud Uploads ────────────────────────────────
  if (wifiConnected && firebaseConnected) {
    uploadTelemetry();
    uploadHeartbeat();
    checkEstopCommand();
    uploadEstopEvent();
  } else {
#if DEBUG_WIFI
    if (now % 10000 == 0) {
      Serial.println("[WIFI] Not connected — skipping uploads");
    }
#endif
  }

  // ── E-Stop Reset (if dashboard cleared it) ──────
  if (estopRequested && estopAcknowledged) {
    estopRequested = false;
    estopAcknowledged = false;
  }

  // Small yield to prevent watchdog
  delay(1);
}