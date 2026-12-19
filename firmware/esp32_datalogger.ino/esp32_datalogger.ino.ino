#include <Wire.h>

// ==================== Config ====================
constexpr uint8_t  MPU_ADDR    = 0x68;
constexpr int      BUFFER_SIZE = 256;      // Match your NanoEdge Step 1 buffer size
constexpr uint32_t SAMPLE_MS   = 10;      // 100 Hz sampling (1000 / 10)
constexpr uint32_t BAUD_RATE   = 115200;
constexpr float    ACCEL_SCALE = 16384.0f; // ±2g range

// Default ESP32 I2C pins (change if wired differently)
constexpr int SDA_PIN = 21;
constexpr int SCL_PIN = 22;

void mpuWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission(true);
}

void mpuReadAccel(float &ax, float &ay, float &az) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(0x3B); // ACCEL_XOUT_H
  Wire.endTransmission(false);
  Wire.requestFrom(MPU_ADDR, static_cast<uint8_t>(6), true);

  int16_t rawX = (Wire.read() << 8) | Wire.read();
  int16_t rawY = (Wire.read() << 8) | Wire.read();
  int16_t rawZ = (Wire.read() << 8) | Wire.read();

  ax = rawX / ACCEL_SCALE;
  ay = rawY / ACCEL_SCALE;
  az = rawZ / ACCEL_SCALE;
}

void setup() {
  Serial.begin(BAUD_RATE);
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);

  // Wake up MPU6050 & set ±2g range
  mpuWrite(0x6B, 0x00); // PWR_MGMT_1: clear sleep bit
  mpuWrite(0x1C, 0x00); // ACCEL_CONFIG: ±2g

  // Give serial monitor / NanoEdge time to ignore ESP32 boot log
  delay(2000);
}

void loop() {
  for (int i = 0; i < BUFFER_SIZE; i++) {
    uint32_t t0 = millis();
    float ax, ay, az;
    mpuReadAccel(ax, ay, az);

    if (i > 0) Serial.print(' ');
    Serial.print(ax, 4);
    Serial.print(' ');
    Serial.print(ay, 4);
    Serial.print(' ');
    Serial.print(az, 4);

    while (millis() - t0 < SAMPLE_MS) {
      // Wait for next 100 Hz tick
    }
  }
  Serial.println(); // End of one buffer
}
