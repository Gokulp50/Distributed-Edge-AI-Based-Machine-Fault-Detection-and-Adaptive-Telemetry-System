import json
import random
import time
import requests

from telemetry_generator import build_uart_frame, compute_features, generate_window

DASHBOARD_URL = "http://127.0.0.1:8000/api/telemetry"

ADAPTIVE_POLICY = {
    "NORMAL": {"fs": 100, "interval_ms": 2000, "severity": "INFO"},
    "WARNING": {"fs": 200, "interval_ms": 500, "severity": "WARNING"},
    "ANOMALY": {"fs": 400, "interval_ms": 200, "severity": "CRITICAL"},
    "SENSOR_ERROR": {"fs": 100, "interval_ms": 1000, "severity": "ERROR"},
}

SCENARIO = [
    ("NORMAL", 8),
    ("WARNING", 5),
    ("ANOMALY", 8),
    ("NORMAL", 6),
    ("SENSOR_ERROR", 2),
]


def main() -> None:
    seq = 0
    start_ms = int(time.time() * 1000)
    print(f"Starting simulated telemetry stream to {DASHBOARD_URL} (Ctrl+C to stop)\n")

    try:
        while True:
            for regime, count in SCENARIO:
                for _ in range(count):
                    now_ms = int(time.time() * 1000) - start_ms
                    xs, ys, zs, sensor_err = generate_window(regime)
                    feats = compute_features(xs)
                    policy = ADAPTIVE_POLICY[regime]

                    if sensor_err:
                        score = None
                        temp_c, hum_pct = None, None
                        mpu_status, dht_status = "ERROR", "OK"
                    else:
                        if regime == "NORMAL":
                            score = round(random.uniform(0.08, 0.30), 3)
                        elif regime == "WARNING":
                            score = round(random.uniform(0.46, 0.68), 3)
                        else:
                            score = round(random.uniform(0.73, 0.98), 3)
                        temp_c = round(27.0 + random.uniform(-0.4, 0.6), 1)
                        hum_pct = round(54.0 + random.uniform(-1.2, 1.2), 1)
                        mpu_status, dht_status = "OK", "OK"

                    frame = build_uart_frame(
                        msg_type=0x21 if regime in ("ANOMALY", "SENSOR_ERROR") else 0x20,
                        seq=seq,
                        timestamp_ms=now_ms,
                        payload=b"\x00" * 108,
                    )

                    payload = {
                        "protocol_version": 1,
                        "msg_type": "ALERT_EVENT" if regime in ("ANOMALY", "SENSOR_ERROR") else "TELEMETRY_REPORT",
                        "seq": seq,
                        "timestamp_ms": now_ms,
                        "data_source": "SIMULATED",
                        "experiment_mode": "STAT_FEATURES",
                        "ai_engine": "MOCK_AI",
                        "score_type": "MOCK_NORMALIZED",
                        "score_direction": "HIGHER_IS_WORSE",
                        "learning_status": "COMPLETE",
                        "machine_state": regime,
                        "severity": policy["severity"],
                        "anomaly_score": score,
                        "threshold_warning": 0.45,
                        "threshold_anomaly": 0.70,
                        "sensor_error": sensor_err,
                        "sensors": {
                            "mpu6050_status": mpu_status,
                            "dht11_status": dht_status,
                            "accel_x_g": xs[-1],
                            "accel_y_g": ys[-1],
                            "accel_z_g": zs[-1],
                            "temp_ambient_c": temp_c,
                            "humidity_pct": hum_pct,
                            "features": feats,
                        },
                        "adaptive": {
                            "sampling_rate_hz": policy["fs"],
                            "report_interval_ms": policy["interval_ms"],
                            "uart_frame_bytes": len(frame),
                            "http_payload_bytes": 0,
                            "packet_bytes": len(frame),
                        },
                        "health": {
                            "esp32_connected": True,
                            "stm32_connected": True,
                            "esp8266_wifi_connected": True,
                            "invalid_packets": 0,
                            "reconnections": 0,
                        },
                    }
                    payload["adaptive"]["http_payload_bytes"] = len(json.dumps(payload).encode("utf-8"))

                    try:
                        r = requests.post(DASHBOARD_URL, json=payload, timeout=3)
                        print(
                            f"[seq={seq:04d}] state={regime:12s} score={str(score):5s} "
                            f"fs={policy['fs']:3d}Hz int={policy['interval_ms']:4d}ms "
                            f"uart={len(frame)}B http={r.status_code}"
                        )
                    except requests.RequestException as exc:
                        print(f"[seq={seq:04d}] POST failed: {exc}")

                    seq = (seq + 1) % 65536
                    time.sleep(policy["interval_ms"] / 1000.0)
    except KeyboardInterrupt:
        print("\nSimulator stopped.")


if __name__ == "__main__":
    main()
