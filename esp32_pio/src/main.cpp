#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

const char* WIFI_SSID = "ISILAB CR";
const char* WIFI_PASSWORD = "isilab.ncut.CR";
const char* FIREBASE_URL =
"https://healthmoniter-45d7e-default-rtdb.firebaseio.com";

unsigned long lastTelemetry = 0;
unsigned long lastHeartbeat = 0;
int frameCounter = 0;

void connectWiFi() {
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[WIFI] Connecting");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.println("[WIFI] Connected");
  Serial.println(WiFi.localIP());
}

void sendHeartbeat() {
  HTTPClient http;
  String url =
    String(FIREBASE_URL) +
    "/heartbeat/device_01.json";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");
  StaticJsonDocument<256> doc;
  doc["online"] = true;
  doc["rssi"] = WiFi.RSSI();
  doc["uptime"] = millis();
  String payload;
  serializeJson(doc, payload);
  int code = http.PUT(payload);
  Serial.printf("[HB] %d\n", code);
  http.end();
}

void pushTelemetry() {
  HTTPClient http;
  String url =
    String(FIREBASE_URL) +
    "/telemetry/frame_" +
    String(millis()) +
    ".json";
  http.begin(url);
  http.addHeader("Content-Type", "application/json");

  StaticJsonDocument<512> doc;

  // ===== LIVE SENSOR SIMULATION =====
  float t = millis() / 1000.0;
  int x = sin(t * 1.2) * 180 + random(-10,10);
  int y = cos(t * 0.9) * 140 + random(-10,10);
  int z = sin(t * 1.7) * 200 + random(-10,10);
  int vib = abs(x) + abs(y) + abs(z);
  int jerk = vib * random(8,15);
  int smooth = random(70,100);
  int seismic = map(vib,0,600,0,100);
  int vvel = map(vib,0,600,0,80);
  float tq =
    constrain(
      (jerk / 2500.0) +
      (seismic / 35.0),
      0,
      10
    );

  String stage = "STEADY";
  if (tq > 7)
    stage = "SEISMIC";
  else if (tq > 5)
    stage = "RESONANCE";
  else if (tq > 3)
    stage = "ACCEL";
  else
    stage = "STEADY";

  String mode =
    tq > 4 ? "burst" : "normal";

  // ===== JSON =====
  doc["x"] = x;
  doc["y"] = y;
  doc["z"] = z;
  doc["vib"] = vib;
  doc["jerk"] = jerk;
  doc["smooth"] = smooth;
  doc["tq"] = tq;
  doc["stage"] = stage;
  doc["mode"] = mode;
  doc["seismic"] = seismic;
  doc["vvel"] = vvel;
  doc["liveness"] = false;
  doc["training_samples"] =
    min(frameCounter, 300);
  doc["training_total"] = 300;
  doc["model_ready"] =
    frameCounter > 300;
  doc["ts"] = millis();

  String payload;
  serializeJson(doc, payload);
  int code = http.PUT(payload);
  Serial.printf(
    "[FB] Frame=%d TQ=%.2f Stage=%s HTTP=%d\n",
    frameCounter,
    tq,
    stage.c_str(),
    code
  );
  http.end();
  frameCounter++;
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  connectWiFi();
  Serial.println();
  Serial.println("=================================");
  Serial.println("APP045 FIREBASE LIVE TELEMETRY");
  Serial.println("=================================");
}

void loop() {
  if (millis() - lastTelemetry > 100) {
    lastTelemetry = millis();
    pushTelemetry();
  }
  if (millis() - lastHeartbeat > 5000) {
    lastHeartbeat = millis();
    sendHeartbeat();
  }
}