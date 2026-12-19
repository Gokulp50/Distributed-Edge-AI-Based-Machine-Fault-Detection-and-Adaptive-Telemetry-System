#include <WiFi.h>
#include <WiFiUdp.h>
#include <Wire.h>
#include <DHT.h>
#include <math.h>
#include <stdint.h>

// ==================== Network & Node Config ====================
constexpr const char* NODE_ID    = "MACHINE_01";
constexpr const char* WIFI_SSID  = "TONY";
constexpr const char* WIFI_PASS  = "12345678";
constexpr uint16_t    UDP_PORT   = 4210;

// ==================== Hardware Pins ====================
constexpr int PIN_LED     = 2;   // Onboard TX heartbeat LED
constexpr int PIN_I2C_SDA = 21;  // MPU6050 SDA
constexpr int PIN_I2C_SCL = 22;  // MPU6050 SCL
constexpr int PIN_DHT11   = 4;   // DHT11 Data

constexpr uint32_t DEBUG_BAUD = 115200;

// ==================== MPU6050 Registers ====================
constexpr uint8_t MPU6050_ADDR          = 0x68;
constexpr uint8_t MPU6050_REG_PWR_MGMT  = 0x6B;
constexpr uint8_t MPU6050_REG_ACCEL_CFG = 0x1C;
constexpr uint8_t MPU6050_REG_ACCEL_X   = 0x3B;

// ==================== Fixed Timing Intervals ====================
constexpr uint32_t SAMPLE_PERIOD_US   = 10000; // 100 Hz MPU6050 sampling
constexpr uint32_t REPORT_INTERVAL_MS = 500;   // Send EVERY window (2 Hz)
constexpr uint32_t DHT_PERIOD_MS      = 2000;  // 0.5 Hz DHT11 read
constexpr uint32_t MPU_RETRY_MS       = 1000;

// ==================== Globals ====================
DHT dht(PIN_DHT11, DHT11);
WiFiUDP udp;

float mpuLsbPerG = 8192.0f; // Auto-verified during initMPU6050()

uint32_t seqCounter   = 0;
uint32_t lastSampleUs = 0;
uint32_t lastReportMs = 0;
uint32_t lastDhtMs    = 0;
uint32_t lastMpuTryMs = 0;
bool     ledState     = false;

float lastAx = 0.0f, lastAy = 0.0f, lastAz = 0.0f;
float lastTempC = NAN, lastHumPct = NAN;
bool  mpuOk = false;
bool  dhtOk = false;

// Window accumulators
float    sumSq       = 0.0f;
float    peakG       = 0.0f;
uint32_t windowCount = 0;

// ==================== MPU6050 Helpers ====================
bool initMPU6050() {
  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(MPU6050_REG_PWR_MGMT);
  Wire.write(0x00); // Wake device
  if (Wire.endTransmission() != 0) return false;

  delay(50);

  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(MPU6050_REG_ACCEL_CFG);
  Wire.write(0x08); // ±4g full scale
  if (Wire.endTransmission() != 0) return false;

  delay(10);

  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(MPU6050_REG_ACCEL_CFG);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(MPU6050_ADDR, static_cast<uint8_t>(1)) != 1) return false;

  uint8_t cfg = Wire.read();
  uint8_t afs = (cfg >> 3) & 0x03;
  switch (afs) {
    case 0: mpuLsbPerG = 16384.0f; break; // ±2g
    case 1: mpuLsbPerG = 8192.0f;  break; // ±4g
    case 2: mpuLsbPerG = 4096.0f;  break; // ±8g
    case 3: mpuLsbPerG = 2048.0f;  break; // ±16g
  }
  return true;
}

void ensureMpuRange() {
  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(MPU6050_REG_ACCEL_CFG);
  if (Wire.endTransmission(false) == 0 &&
      Wire.requestFrom(MPU6050_ADDR, static_cast<uint8_t>(1)) == 1) {
    uint8_t cfg = Wire.read();
    if (((cfg >> 3) & 0x03) != 1) {
      Serial.println("MPU6050 range reset detected — reinitializing to ±4g...");
      initMPU6050();
    }
  }
}

bool readMPU6050(float& ax, float& ay, float& az) {
  Wire.beginTransmission(MPU6050_ADDR);
  Wire.write(MPU6050_REG_ACCEL_X);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(MPU6050_ADDR, static_cast<uint8_t>(6)) != 6) return false;

  int16_t rx = (Wire.read() << 8) | Wire.read();
  int16_t ry = (Wire.read() << 8) | Wire.read();
  int16_t rz = (Wire.read() << 8) | Wire.read();

  ax = rx / mpuLsbPerG;
  ay = ry / mpuLsbPerG;
  az = rz / mpuLsbPerG;
  return true;
}

// ==================== Wi-Fi Helper ====================
void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting to Wi-Fi: %s", WIFI_SSID);
  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 8000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println(WiFi.status() == WL_CONNECTED
    ? String("\nWi-Fi OK | IP: ") + WiFi.localIP().toString() +
      " | Broadcast: " + WiFi.broadcastIP().toString()
    : "\nWi-Fi pending (will retry)...");
}

// ==================== Direct UDP Broadcast Sender ====================
void sendWindowUDP(float rms, float peak, float crest, uint32_t nSamples) {
  const uint32_t seq = seqCounter++;
  const uint32_t ts  = millis();

  char json[340];
  int len = 0;
  if (dhtOk) {
    len = snprintf(json, sizeof(json),
      "{\"node_id\":\"%s\",\"seq\":%lu,\"ts\":%lu,\"n\":%lu,"
      "\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,"
      "\"rms\":%.4f,\"peak\":%.4f,\"crest\":%.3f,"
      "\"temp\":%.1f,\"hum\":%.1f,\"mpu_ok\":%d,\"dht_ok\":1}",
      NODE_ID, (unsigned long)seq, (unsigned long)ts, (unsigned long)nSamples,
      lastAx, lastAy, lastAz, rms, peak, crest,
      lastTempC, lastHumPct, mpuOk ? 1 : 0);
  } else {
    len = snprintf(json, sizeof(json),
      "{\"node_id\":\"%s\",\"seq\":%lu,\"ts\":%lu,\"n\":%lu,"
      "\"ax\":%.3f,\"ay\":%.3f,\"az\":%.3f,"
      "\"rms\":%.4f,\"peak\":%.4f,\"crest\":%.3f,"
      "\"temp\":null,\"hum\":null,\"mpu_ok\":%d,\"dht_ok\":0}",
      NODE_ID, (unsigned long)seq, (unsigned long)ts, (unsigned long)nSamples,
      lastAx, lastAy, lastAz, rms, peak, crest,
      mpuOk ? 1 : 0);
  }

  int sent = 0;
  if (WiFi.status() == WL_CONNECTED && len > 0) {
    IPAddress targetIp = WiFi.broadcastIP();
    if (targetIp == IPAddress(0, 0, 0, 0)) {
      targetIp = IPAddress(255, 255, 255, 255);
    }
    udp.beginPacket(targetIp, UDP_PORT);
    udp.write(reinterpret_cast<const uint8_t*>(json), len);
    sent = udp.endPacket(); // 1 = OK, 0 = fail
  } else {
    connectWiFi();
  }

  ledState = !ledState;
  digitalWrite(PIN_LED, ledState ? HIGH : LOW);

  Serial.printf("[%s seq=%04lu n=%02lu] UDP=%s | az=%.2f rms=%.3fg peak=%.3fg crest=%.2f | T=%.1fC H=%.1f%%\n",
    NODE_ID, (unsigned long)seq, (unsigned long)nSamples,
    sent ? "OK" : "FAIL",
    lastAz, rms, peak, crest,
    dhtOk ? lastTempC : -1.0f,
    dhtOk ? lastHumPct : -1.0f);
}

// ==================== Arduino Lifecycle ====================
void setup() {
  pinMode(PIN_LED, OUTPUT);
  Serial.begin(DEBUG_BAUD);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(400000);
  dht.begin();
  mpuOk = initMPU6050();

  connectWiFi();
  Serial.printf("Node %s UDP broadcast -> %s:%u | MPU6050=%s | lsb=%.0f\n",
                NODE_ID, WiFi.broadcastIP().toString().c_str(), UDP_PORT,
                mpuOk ? "OK" : "ERR", mpuLsbPerG);

  lastSampleUs = micros();
  lastReportMs = millis();
  lastDhtMs    = millis();
  lastMpuTryMs = millis();
}

void loop() {
  const uint32_t nowUs = micros();
  const uint32_t nowMs = millis();

  // 1. 100 Hz MPU6050 sampling
  if (nowUs - lastSampleUs >= SAMPLE_PERIOD_US) {
    lastSampleUs = nowUs;
    if (readMPU6050(lastAx, lastAy, lastAz)) {
      mpuOk = true;
      float mag = sqrtf(lastAx * lastAx + lastAy * lastAy + lastAz * lastAz);
      float dyn = fabsf(mag - 1.0f);
      sumSq += dyn * dyn;
      if (dyn > peakG) peakG = dyn;
      windowCount++;
    } else {
      mpuOk = false;
      if (nowMs - lastMpuTryMs >= MPU_RETRY_MS) {
        lastMpuTryMs = nowMs;
        initMPU6050();
      }
    }
  }

  // 2. 0.5 Hz DHT11 read
  if (nowMs - lastDhtMs >= DHT_PERIOD_MS) {
    lastDhtMs = nowMs;
    float h = dht.readHumidity();
    float t = dht.readTemperature();
    if (!isnan(h) && !isnan(t)) {
      lastTempC  = t;
      lastHumPct = h;
      dhtOk = true;
    } else {
      dhtOk = false;
    }
  }

  // 3. Fire EVERY 500 ms window over UDP (zero blocking)
  if (nowMs - lastReportMs >= REPORT_INTERVAL_MS) {
    lastReportMs = nowMs;

    float rms = 0.0f, peak = 0.0f, crest = 0.0f;
    uint32_t n = windowCount;
    if (mpuOk && n > 0) {
      rms   = sqrtf(sumSq / static_cast<float>(n));
      peak  = peakG;
      crest = (rms > 1e-4f) ? (peak / rms) : 0.0f;
    }

    if (mpuOk && rms > 0.8f) {
      ensureMpuRange();
    }

    sumSq = 0.0f;
    peakG = 0.0f;
    windowCount = 0;

    sendWindowUDP(rms, peak, crest, n);
  }
}
