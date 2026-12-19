import json
from pathlib import Path
from fastapi.testclient import TestClient

from dashboard.backend.main import app

client = TestClient(app)
EXAMPLES = json.loads(
    (Path(__file__).resolve().parents[2] / "protocol" / "message_examples.json").read_text()
)


def test_telemetry_ingest_and_export():
    client.post("/api/reset")
    pkt = EXAMPLES["normal_simulated"]
    r = client.post("/api/telemetry", json=pkt)
    assert r.status_code == 200
    assert r.json()["status"] == "ok"

    state = client.get("/api/state").json()
    assert state["snapshot"]["stats"]["total_packets"] == 1
    assert state["snapshot"]["latest"]["data_source"] == "SIMULATED"
    assert state["snapshot"]["latest"]["sensors"]["mpu6050_status"] == "OK"

    csv_resp = client.get("/api/export/telemetry.csv")
    assert csv_resp.status_code == 200
    assert "uart_frame_bytes" in csv_resp.text


def test_sensor_error_creates_alert():
    client.post("/api/reset")
    r = client.post("/api/telemetry", json=EXAMPLES["sensor_error_mpu6050"])
    assert r.status_code == 200
    state = client.get("/api/state").json()
    assert len(state["alerts"]) == 1
    assert state["alerts"][0]["condition"] == "SENSOR_ERROR"


def test_invalid_payload_rejected():
    r = client.post("/api/telemetry", json={"bad": "data"})
    assert r.status_code == 422
