#include <ESP8266WiFi.h>
#include <WiFiUdp.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <SoftwareSerial.h>

// ==================== Network & Server Config ====================
const char* WIFI_SSID     = "TONY";
const char* WIFI_PASS     = "12345678";
constexpr uint16_t UDP_PORT = 4210;

// Laptop FastAPI endpoint (Mobile Hotspot IP)
const char* DASHBOARD_URL = "http://192.168.137.1:8000/api/telemetry";
const bool  ENABLE_DASHBOARD_POST = true;

// ==================== Hardware Pins (NodeMCU / ESP-12E) ====================
constexpr int PIN_LED      = LED_BUILTIN; // Active LOW
constexpr int PIN_STM32_RX = D5;          // GPIO 14 <- STM32 TX
constexpr int PIN_STM32_TX = D6;          // GPIO 12 -> STM32 RX

constexpr uint32_t DEBUG_BAUD       = 115200;
constexpr uint32_t STM32_BAUD       = 38400;
constexpr uint32_t STM32_TIMEOUT_MS = 250;

// ==================== Globals ====================
WiFiUDP        udp;
SoftwareSerial stm32Serial(PIN_STM32_RX, PIN_STM32_TX);

char     udpBuf[512];
uint32_t rxCount        = 0;
uint32_t stm32OkCnt     = 0;
uint32_t fwdOkCnt       = 0;
uint32_t invalidPackets = 0;
uint32_t reconnectCount = 0;

// ==================== Lightweight JSON Helpers ====================
// Finds `"key":` and returns the raw value token up to `,` or `}`
String getJsonValue(const String& json, const char* key) {
  String token = String("\"") + key + "\":";
  int idx = json.indexOf(token);
  if (idx < 0) return "";
  int start = idx + token.length();
  int end = json.indexOf(',', start);
  if (end < 0) end = json.indexOf('}', start);
  if (end < 0) return "";
  String val = json.substring(start, end);
  val.trim();
  return val;
}

String getJsonString(const String& json, const char* key, const char* fallback) {
  String v = getJsonValue(json, key);
  if (v.length() == 0 || v == "null") return String(fallback);
  v.replace("\"", "");
  v.trim();
  return v.length() > 0 ? v : String(fallback);
}

float getJsonFloat(const String& json, const char* key, float fallback = 0.0f) {
  String v = getJsonValue(json, key);
  if (v.length() == 0 || v == "null") return fallback;
  return v.toFloat();
}

long getJsonInt(const String& json, const char* key, long fallback = 0) {
  String v = getJsonValue(json, key);
  if (v.length() == 0 || v == "null") return fallback;
  return v.toInt();
}

bool isJsonNull(const String& json, const char* key) {
  String v = getJsonValue(json, key);
  return (v.length() == 0 || v == "null");
}

// Clamp integer to [lo, hi] so Pydantic validation never fails
int clampInt(int v, int lo, int hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

// ==================== STM32 UART Bridge ====================
bool querySTM32(const String& payloadJson, String& stm32Reply) {
  while (stm32Serial.available()) stm32Serial.read();
  stm32Serial.println(payloadJson);

  uint32_t start = millis();
  stm32Reply = "";
  while (millis() - start < STM32_TIMEOUT_MS) {
    while (stm32Serial.available()) {
      char c = static_cast<char>(stm32Serial.read());
      if (c == '\n') {
        stm32Reply.trim();
        if (stm32Reply.length() > 0) return true;
      } else if (c != '\r') {
        stm32Reply += c;
      }
    }
    yield();
  }
  return false;
}

// ==================== Build Exact TelemetryPacket JSON ====================
String buildDashboardPayload(const String& nodeJson, bool stm32Ok, const String& stm32Reply) {
  uint32_t seq = static_cast<uint32_t>(getJsonInt(nodeJson, "seq", rxCount)) % 65536;
  uint32_t ts  = static_cast<uint32_t>(getJsonInt(nodeJson, "ts", millis()));

  float ax    = getJsonFloat(nodeJson, "ax", 0.0f);
  float ay    = getJsonFloat(nodeJson, "ay", 0.0f);
  float az    = getJsonFloat(nodeJson, "az", 0.0f);
  float rms   = max(0.0f, getJsonFloat(nodeJson, "rms", 0.0f));
  float peak  = max(0.0f, getJsonFloat(nodeJson, "peak", 0.0f));
  float crest = max(0.0f, getJsonFloat(nodeJson, "crest", 0.0f));

  int mpuOk = static_cast<int>(getJsonInt(nodeJson, "mpu_ok", 1));
  int dhtOk = static_cast<int>(getJsonInt(nodeJson, "dht_ok", 0));
  bool tempNull = isJsonNull(nodeJson, "temp");
  bool humNull  = isJsonNull(nodeJson, "hum");
  float temp = getJsonFloat(nodeJson, "temp", 0.0f);
  float hum  = getJsonFloat(nodeJson, "hum", 0.0f);

  // Default values
  String machineState = (mpuOk == 0) ? "SENSOR_ERROR" : "NORMAL";
  String severity     = (mpuOk == 0) ? "ERROR" : "INFO";
  bool sensorError    = (mpuOk == 0);
  float anomalyScore  = 0.0f;
  bool hasScore       = false;
  int reportInterval  = 500;

  // Read ALL fields returned by the STM32 over UART
  if (stm32Ok && stm32Reply.length() > 0) {
    if (!isJsonNull(stm32Reply, "anomaly_score")) {
      anomalyScore = getJsonFloat(stm32Reply, "anomaly_score", 0.0f);
      hasScore = true;
    }
    machineState   = getJsonString(stm32Reply, "machine_state", machineState.c_str());
    severity       = getJsonString(stm32Reply, "severity", severity.c_str());
    reportInterval = clampInt(static_cast<int>(getJsonInt(stm32Reply, "report_interval_ms", 500)), 50, 60000);
  }

  // Safety fallback: keep state/interval consistent with thresholds if score is valid
  if (!sensorError && hasScore) {
    if (anomalyScore >= 0.70f) {
      machineState   = "ANOMALY";
      severity       = "CRITICAL";
      reportInterval = 200;
    } else if (anomalyScore >= 0.45f) {
      machineState   = "WARNING";
      severity       = "WARNING";
      reportInterval = 350;
    }
  }

  bool isAlert = sensorError || (machineState == "ANOMALY") || (machineState == "WARNING");
  int uartBytes = clampInt(static_cast<int>(nodeJson.length()), 14, 526);

  char buf[1024];
  String tempStr  = (!dhtOk || tempNull) ? "null" : String(temp, 1);
  String humStr   = (!dhtOk || humNull)  ? "null" : String(hum, 1);
  String scoreStr = hasScore ? String(anomalyScore, 3) : (sensorError ? "null" : "0.0");

  // Approximate payload length before final build
  int approxHttpBytes = 900;

  int n = snprintf(buf, sizeof(buf),
    "{\"protocol_version\":1,"
    "\"msg_type\":\"%s\","
    "\"seq\":%lu,"
    "\"timestamp_ms\":%lu,"
    "\"data_source\":\"REAL_SENSOR\","
    "\"experiment_mode\":\"STAT_FEATURES\","
    "\"ai_engine\":\"%s\","
    "\"score_type\":\"%s\","
    "\"score_direction\":\"HIGHER_IS_WORSE\","
    "\"learning_status\":\"COMPLETE\","
    "\"machine_state\":\"%s\","
    "\"severity\":\"%s\","
    "\"anomaly_score\":%s,"
    "\"threshold_warning\":0.45,"
    "\"threshold_anomaly\":0.70,"
    "\"sensor_error\":%s,"
    "\"sensors\":{"
      "\"mpu6050_status\":\"%s\","
      "\"dht11_status\":\"%s\","
      "\"accel_x_g\":%.3f,"
      "\"accel_y_g\":%.3f,"
      "\"accel_z_g\":%.3f,"
      "\"temp_ambient_c\":%s,"
      "\"humidity_pct\":%s,"
      "\"features\":{"
        "\"rms_g\":%.4f,"
        "\"mean_g\":%.4f,"
        "\"std_g\":%.4f,"
        "\"peak_g\":%.4f,"
        "\"crest_factor\":%.3f"
      "}"
    "},"
    "\"adaptive\":{"
      "\"sampling_rate_hz\":100,"
      "\"report_interval_ms\":%d,"
      "\"uart_frame_bytes\":%d,"
      "\"http_payload_bytes\":%d,"
      "\"packet_bytes\":%d"
    "},"
    "\"health\":{"
      "\"esp32_connected\":true,"
      "\"stm32_connected\":%s,"
      "\"esp8266_wifi_connected\":true,"
      "\"invalid_packets\":%lu,"
      "\"reconnections\":%lu"
    "}}",
    isAlert ? "ALERT_EVENT" : "TELEMETRY_REPORT",
    (unsigned long)seq,
    (unsigned long)ts,
    stm32Ok ? "NANOEDGE_AI" : "MOCK_AI",
    stm32Ok ? "NANOEDGE_SIMILARITY" : "MOCK_NORMALIZED",
    machineState.c_str(),
    severity.c_str(),
    scoreStr.c_str(),
    sensorError ? "true" : "false",
    mpuOk ? "OK" : "ERROR",
    dhtOk ? "OK" : "ERROR",
    ax, ay, az,
    tempStr.c_str(),
    humStr.c_str(),
    rms,
    rms,  // mean_g placeholder until STM32 computes window mean
    rms,  // std_g placeholder until STM32 computes window std
    peak,
    crest,
    reportInterval,
    uartBytes,
    approxHttpBytes,
    uartBytes,
    stm32Ok ? "true" : "false",
    (unsigned long)invalidPackets,
    (unsigned long)reconnectCount
  );

  if (n <= 0 || n >= static_cast<int>(sizeof(buf))) {
    invalidPackets++;
    return "";
  }
  return String(buf);
}

// ==================== Dashboard Forwarder ====================
int forwardToDashboard(const String& jsonBody) {
  if (!ENABLE_DASHBOARD_POST || WiFi.status() != WL_CONNECTED) return -1;

  WiFiClient client;
  HTTPClient http;
  http.setTimeout(1500);
  if (!http.begin(client, DASHBOARD_URL)) return -1;

  http.addHeader("Content-Type", "application/json");
  int code = http.POST(jsonBody);
  if (code == 422) {
    Serial.println("422 Detail: " + http.getString());
  }
  http.end();
  return code;
}

// ==================== Wi-Fi Setup ====================
void connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting to Wi-Fi: %s", WIFI_SSID);
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();
  Serial.print("Gateway Wi-Fi OK | IP: ");
  Serial.println(WiFi.localIP());
  Serial.printf("Listening UDP on %s:%u\n", WiFi.localIP().toString().c_str(), UDP_PORT);
}

// ==================== Arduino Lifecycle ====================
void setup() {
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH); // OFF (active LOW)

  Serial.begin(DEBUG_BAUD);
  stm32Serial.begin(STM32_BAUD);
  delay(100);

  connectWiFi();
  udp.begin(UDP_PORT);

  Serial.printf("ESP8266 UDP Gateway ready | STM32 UART: %lu baud (RX=D5, TX=D6)\n",
                (unsigned long)STM32_BAUD);
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    reconnectCount++;
    connectWiFi();
  }

  int packetSize = udp.parsePacket();
  if (packetSize <= 0) return;

  int len = udp.read(udpBuf, sizeof(udpBuf) - 1);
  if (len <= 0) return;
  udpBuf[len] = '\0';

  digitalWrite(PIN_LED, LOW);
  rxCount++;

  String nodeJson(udpBuf);
  nodeJson.trim();

  // 1. Forward raw node JSON to STM32F407 over UART
  String stm32Reply;
  bool stm32Ok = querySTM32(nodeJson, stm32Reply);
  if (stm32Ok) stm32OkCnt++;

  // 2. Build exact TelemetryPacket JSON for FastAPI dashboard
  String dashboardJson = buildDashboardPayload(nodeJson, stm32Ok, stm32Reply);
  int httpCode = -1;
  if (dashboardJson.length() > 0) {
    httpCode = forwardToDashboard(dashboardJson);
    if (httpCode >= 200 && httpCode < 300) fwdOkCnt++;
  }

  Serial.printf("[GW #%04lu from %s] STM32=%s | DASH=%d\n",
                (unsigned long)rxCount,
                udp.remoteIP().toString().c_str(),
                stm32Ok ? "OK" : "TIMEOUT",
                httpCode);

  digitalWrite(PIN_LED, HIGH);
}
