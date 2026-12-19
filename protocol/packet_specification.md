# Shared Communication Protocol Specification v1.1

This specification strictly separates **Part A (Binary UART Framing)** from **Part B (Dashboard HTTP JSON)**. All layers (ESP32, STM32, ESP8266, Dashboard) share identical field names and units.

---

## Part A: Binary UART Protocol (ESP32 ↔ STM32 ↔ ESP8266)

### A.1 Serial Settings
- **Baud rate:** 115200
- **Format:** 8 data bits, No parity, 1 stop bit (8N1), No hardware flow control
- **Byte order:** Little-endian for all integers and IEEE-754 `float32` values.

### A.2 Frame Envelope
| Offset | Field | Type | Size (B) | Description |
| :--- | :--- | :--- | :--- | :--- |
| 0 | `sync` | `uint8[2]` | 2 | Fixed preamble: `0xAA, 0x55` |
| 2 | `protocol_version` | `uint8` | 1 | Fixed `0x01` |
| 3 | `msg_type` | `uint8` | 1 | Message type ID (Section A.4) |
| 4 | `seq` | `uint16` | 2 | Rolling sequence number (`0–65535`, wraps to `0`) |
| 6 | `timestamp_ms` | `uint32` | 4 | Sender device uptime in milliseconds |
| 10 | `payload_len` | `uint16` | 2 | Payload length `N` in bytes (`0–512`) |
| 12 | `payload` | `uint8[N]` | `N` | Message-specific binary payload |
| 12+N | `crc16` | `uint16` | 2 | CRC-16/CCITT-FALSE over bytes `[2 .. 12+N-1]` |

**Exact frame size:** `uart_frame_bytes = 14 + N`.

### A.3 CRC-16/CCITT-FALSE Parameters
- Polynomial: `0x1021`
- Initial value: `0xFFFF`
- Reflect In / Out: `false` / `false`
- XorOut: `0x0000`

### A.4 Message Types
| ID | Name | Direction | Purpose |
| :--- | :--- | :--- | :--- |
| `0x01` | `SENSOR_WINDOW_RAW` | ESP32 → STM32 | Experiment 1: raw 3-axis accel window (`ax, ay, az`) |
| `0x02` | `SENSOR_FEATURES` | ESP32 → STM32 | Experiment 2: statistical features + DHT11 ambient |
| `0x10` | `CMD_SET_SAMPLE_RATE` | STM32 → ESP32 | Adaptive sampling-rate command (`uint16 fs_hz`) |
| `0x11` | `CMD_ACK` | ESP32 → STM32 | Command acknowledgement (`uint16 ack_seq`, `uint8 status`) |
| `0x20` | `TELEMETRY_REPORT` | STM32 → ESP8266 | Periodic machine condition & telemetry report |
| `0x21` | `ALERT_EVENT` | STM32 → ESP8266 | Immediate `WARNING`, `ANOMALY`, or `SENSOR_ERROR` alert |

### A.5 Sequence & Invalid-Packet Handling
1. **Sync loss:** Discard bytes until `0xAA 0x55` is matched.
2. **Length check:** If `payload_len > 512`, increment `invalid_packets` and drop frame.
3. **CRC check:** Recompute CRC-16 over `[protocol_version .. end_of_payload]`. On mismatch, increment `invalid_packets` and drop frame. **Never pass failed frames to AI.**
4. **Sequence tracking:** Expected next sequence is `(last_seq + 1) % 65536`. If `seq != expected` and forward gap `< 1000`, add gap to `packet_loss`.
5. **Sensor error isolation:** If `mpu6050_status != "OK"`, set `machine_state = "SENSOR_ERROR"`, set `anomaly_score = null`, and skip AI inference. If only `dht11_status != "OK"`, keep vibration monitoring active and set `temp_ambient_c`/`humidity_pct` to `null`.

---

## Part B: Dashboard HTTP JSON Protocol (ESP8266 → Laptop)

- **Endpoint:** `POST /api/telemetry`
- **Content-Type:** `application/json`

### B.1 Key Field Semantics
- `timestamp_ms`: Device uptime in milliseconds (`uint32`), originating from the STM32/ESP32 sender. The dashboard separately records server-side UTC arrival time as `received_at`.
- `data_source`: `"SIMULATED"` (software simulator) or `"REAL_SENSOR"` (physical hardware).
- `ai_engine`: `"MOCK_AI"` (stub/simulated score) or `"NANOEDGE_AI"` (real NanoEdge AI Studio library).
- `score_type` & `score_direction`:
  - `MOCK_NORMALIZED` + `HIGHER_IS_WORSE`: Range `0.0` (normal) to `1.0` (severe anomaly).
    - `< threshold_warning` (0.45) → `NORMAL`
    - `>= threshold_warning` and `< threshold_anomaly` (0.70) → `WARNING`
    - `>= threshold_anomaly` → `ANOMALY`
  - `NANOEDGE_SIMILARITY` + `LOWER_IS_WORSE`: Percentage/ratio where lower similarity indicates anomaly (to be calibrated in Phase 4).
- `sensors.mpu6050_status` / `sensors.dht11_status`: `"OK"`, `"ERROR"`, or `"DISCONNECTED"`.
- `adaptive.uart_frame_bytes` (aliased as `packet_bytes`): Exact STM32→ESP8266 UART binary frame size (`14 + payload_len`).
- `adaptive.http_payload_bytes`: Exact UTF-8 byte length of the HTTP JSON payload sent by ESP8266.

### B.2 Cross-Layer Naming Consistency
| Concept | ESP32 / STM32 C Struct | Dashboard JSON | Type / Unit |
| :--- | :--- | :--- | :--- |
| RMS vibration | `rms_g` | `sensors.features.rms_g` | `float32` (g) |
| Peak acceleration | `peak_g` | `sensors.features.peak_g` | `float32` (g) |
| Crest factor | `crest_factor` | `sensors.features.crest_factor` | `float32` (ratio) |
| Ambient temp | `temp_ambient_c` | `sensors.temp_ambient_c` | `float32` (°C) |
| Ambient humidity | `humidity_pct` | `sensors.humidity_pct` | `float32` (% RH) |
| Sampling rate | `sampling_rate_hz` | `adaptive.sampling_rate_hz` | `uint16` (Hz) |
| Report interval | `report_interval_ms` | `adaptive.report_interval_ms` | `uint32` (ms) |
