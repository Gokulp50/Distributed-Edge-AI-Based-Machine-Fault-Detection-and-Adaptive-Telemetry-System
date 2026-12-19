# Distributed Edge-AI Based Machine Fault Detection and Adaptive Telemetry System

A real-time, distributed IoT and Edge-AI predictive maintenance system that acquires 3-axis vibration and ambient environmental data, executes unsupervised anomaly detection directly on an **STM32F407VG** microcontroller using **NanoEdge AI Studio**, dynamically adapts telemetry reporting intervals based on machine health, and streams live analytics to a **FastAPI + WebSocket** dashboard.

---

## System Architecture

```text
[ESP32 Sensor Node]
  ├─ MPU6050 (I2C: SDA=21, SCL=22, ±4g, 100 Hz)
  └─ DHT11   (GPIO 4, 0.5 Hz)
        │
        │  Wi-Fi UDP Broadcast (Port 4210, JSON)
        ▼
[ESP8266 NodeMCU Gateway]
  ├─ Receives UDP broadcast packets (immune to DHCP IP changes)
  └─ Bridges JSON to STM32 via SoftwareSerial (38400 baud, RX=D5, TX=D6)
        │
        │  UART (38400 baud, PA2/PA3 on STM32 USART2)
        ▼
[STM32F407VG Discovery (Edge-AI Engine)]
  ├─ Parses raw axes (ax, ay, az) and window features (rms, peak, crest)
  ├─ Runs NanoEdge AI unsupervised anomaly detection (libneai.a, Hard-FPU)
  └─ Returns machine_state, severity, anomaly_score & report_interval_ms
        │
        │  HTTP POST (http://192.168.137.1:8000/api/telemetry)
        ▼
[FastAPI Backend + WebSocket Server]
  ├─ Validates TelemetryPacket schema via Pydantic
  ├─ Tracks packet loss, adaptive bandwidth savings & alert history
  └─ Provides CSV exports (/api/export/telemetry.csv, /alerts.csv)
        │
        │  WebSocket (/ws)
        ▼
[Live Web Dashboard (http://127.0.0.1:8000)]
```

---

## Repository Structure

```text
Machine-Fault-Detection/
├── Core/                      # STM32F407 HAL application source & headers (main.c, NanoEdgeAI.h, libneai.a)
├── Drivers/                   # STM32F4xx HAL & CMSIS drivers
├── stm32/                     # STM32CubeIDE project & linker files (.ioc, .project, .cproject, *.ld)
├── firmware/                  # ESP32 UDP sensor node, ESP8266 gateway & NanoEdge Python capture script
├── dashboard/                 # FastAPI backend (main.py) and live WebSocket frontend
├── libneai_project-*/         # Exported NanoEdge AI Studio v5.3.0 library archive
├── protocol/                  # Telemetry packet schema & protocol definitions
├── results/                   # Demo video (dashboard.mp4) and captured results
├── simulation/                # Simulation scripts & test data generators
├── docs/                      # Architecture notes & project documentation
├── tests/                     # Automated backend & protocol tests
└── .gitignore                 # Excludes .venv, build artifacts & caches
```

---

## Key Features

* **100 Hz Real-Time Sensing:** ESP32 samples the MPU6050 at 100 Hz (±4g) and DHT11 at 0.5 Hz, computing window RMS, peak, and crest factor.
* **Zero-Config Wireless Link:** ESP32 transmits via **Wi-Fi UDP Broadcast** (`WiFi.broadcastIP()`, port `4210`), so the ESP8266 gateway receives packets automatically even when DHCP reassigns its IP.
* **On-Device Edge-AI (STM32F407):** Unsupervised anomaly detection built with **NanoEdge AI Studio v5.3.0** (`3 axes × 256 samples = 768 floats/buffer`, Hard-Float FPU ABI).
* **Adaptive Telemetry:** Dynamically adjusts `report_interval_ms` based on detected machine health:

  | State | Anomaly Score | Severity | Reporting Interval | Bandwidth Saved\* |
  | :--- | :---: | :---: | :---: | :---: |
  | `NORMAL` | `< 0.45` | `INFO` | `500 ms` | **60%** |
  | `WARNING` | `0.45 – 0.69` | `WARNING` | `350 ms` | \~43% |
  | `ANOMALY` | `≥ 0.70` | `CRITICAL` | `200 ms` | 0% (Full rate) |
  | *(Compared against a fixed 200 ms / 5 Hz baseline.)* |  |  |  |  |
* **Live Web Dashboard:** Real-time 3-axis acceleration, temperature/humidity, anomaly score vs. threshold plots, adaptive interval chart, alert log, and one-click CSV exports.

---

## Hardware Wiring

| Connection | From | To |
| :--- | :--- | :--- |
| **MPU6050 (I2C)** | SDA / SCL | ESP32 `GPIO 21` / `GPIO 22` |
| **DHT11 (Data)** | DATA | ESP32 `GPIO 4` |
| **Gateway → STM32** | ESP8266 `D6` (TX) | STM32 `PA3` (`USART2_RX`) |
| **STM32 → Gateway** | STM32 `PA2` (`USART2_TX`) | ESP8266 `D5` (RX) |
| **Common Ground** | ESP8266 `GND` | STM32 `GND` |

---

## Quick Start

### 1. Run the Dashboard Backend

```powershell
cd dashboard
uvicorn main:app --host 0.0.0.0 --port 8000
```

Open **`http://127.0.0.1:8000`** in your browser.

### 2. Flash the Firmware

* **ESP32 Sensor Node (`firmware/`):** Update `WIFI_SSID` / `WIFI_PASS` and flash via Arduino IDE.
* **ESP8266 Gateway (`firmware/`):** Update `WIFI_SSID` / `WIFI_PASS` and `DASHBOARD_URL` (default `http://192.168.137.1:8000/api/telemetry` for Windows Mobile Hotspot), then flash via Arduino IDE.
* **STM32F407VG (`Core/` & `stm32/`):** Open in STM32CubeIDE (ensure `-l neai`, `-L "../Core/Lib"`, and **Hard-Float ABI** are enabled), build, and flash.

### 3. (Optional) Capture Fresh NanoEdge Training Data

Flash the standalone ESP32 datalogger sketch, close Arduino Serial Monitor, and run:

```powershell
cd firmware
pip install pyserial
python capture_nanoedge.py normal.csv
python capture_nanoedge.py abnormal.csv
```

---

## Demo

A full recording of the live dashboard responding to real vibration anomalies and adaptive reporting intervals is available in [`results/dashboard.mp4`](results/dashboard.mp4).

---

## License

Developed as a final-year engineering project.