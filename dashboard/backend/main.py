import csv
import io
import json
from collections import deque
from datetime import datetime, timezone
from pathlib import Path
from typing import Deque, List, Literal, Optional, Set

from fastapi import FastAPI, HTTPException, WebSocket, WebSocketDisconnect
from fastapi.responses import FileResponse, StreamingResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

BASE_DIR = Path(__file__).resolve().parent.parent
FRONTEND_DIR = BASE_DIR / "frontend"

MAX_HISTORY = 300
MAX_ALERTS = 200
# Baseline fixed-rate comparison: 5 Hz (200 ms interval) continuous reporting
FIXED_BASELINE_INTERVAL_MS = 200


class FeatureSet(BaseModel):
    rms_g: float = Field(..., ge=0.0)
    mean_g: float
    std_g: float = Field(..., ge=0.0)
    peak_g: float = Field(..., ge=0.0)
    crest_factor: float = Field(..., ge=0.0)


class SensorPayload(BaseModel):
    mpu6050_status: Literal["OK", "ERROR", "DISCONNECTED"] = "OK"
    dht11_status: Literal["OK", "ERROR", "DISCONNECTED"] = "OK"
    accel_x_g: float
    accel_y_g: float
    accel_z_g: float
    temp_ambient_c: Optional[float] = None
    humidity_pct: Optional[float] = None
    features: FeatureSet


class AdaptivePayload(BaseModel):
    sampling_rate_hz: int = Field(..., ge=1, le=2000)
    report_interval_ms: int = Field(..., ge=50, le=60000)
    uart_frame_bytes: int = Field(..., ge=14, le=526)
    http_payload_bytes: int = Field(..., ge=1, le=4096)
    packet_bytes: int = Field(..., ge=14, le=526)


class HealthPayload(BaseModel):
    esp32_connected: bool = True
    stm32_connected: bool = True
    esp8266_wifi_connected: bool = True
    invalid_packets: int = Field(0, ge=0)
    reconnections: int = Field(0, ge=0)


class TelemetryPacket(BaseModel):
    protocol_version: int = Field(1, ge=1, le=1)
    msg_type: Literal["TELEMETRY_REPORT", "ALERT_EVENT"] = "TELEMETRY_REPORT"
    seq: int = Field(..., ge=0, le=65535)
    timestamp_ms: int = Field(..., ge=0)
    data_source: Literal["SIMULATED", "REAL_SENSOR"] = "SIMULATED"
    experiment_mode: Literal["RAW_3AXIS", "STAT_FEATURES"] = "STAT_FEATURES"
    ai_engine: Literal["MOCK_AI", "NANOEDGE_AI"] = "MOCK_AI"
    score_type: Literal["MOCK_NORMALIZED", "NANOEDGE_SIMILARITY"] = "MOCK_NORMALIZED"
    score_direction: Literal["HIGHER_IS_WORSE", "LOWER_IS_WORSE"] = "HIGHER_IS_WORSE"
    learning_status: Literal["IDLE", "LEARNING", "COMPLETE"] = "COMPLETE"
    machine_state: Literal["NORMAL", "WARNING", "ANOMALY", "SENSOR_ERROR"]
    severity: Literal["INFO", "WARNING", "CRITICAL", "ERROR"] = "INFO"
    anomaly_score: Optional[float] = None
    threshold_warning: float = 0.45
    threshold_anomaly: float = 0.70
    sensor_error: bool = False
    sensors: SensorPayload
    adaptive: AdaptivePayload
    health: HealthPayload


class SystemStore:
    def __init__(self) -> None:
        self.reset()

    def reset(self) -> None:
        self.history: Deque[dict] = deque(maxlen=MAX_HISTORY)
        self.alerts: Deque[dict] = deque(maxlen=MAX_ALERTS)
        self.latest: Optional[dict] = None
        self.last_seq: Optional[int] = None
        self.packet_loss: int = 0
        self.total_packets: int = 0
        self.total_uart_bytes: int = 0
        self.total_http_bytes: int = 0
        self.total_anomalies: int = 0
        self.invalid_packets: int = 0
        self.reconnections: int = 0
        self.fixed_baseline_packets: int = 0
        self.fixed_baseline_bytes: int = 0
        self.last_rx_iso: Optional[str] = None
        self.elapsed_ms_total: int = 0

    def ingest(self, pkt: TelemetryPacket) -> dict:
        now_iso = datetime.now(timezone.utc).isoformat()
        record = pkt.model_dump()
        record["received_at"] = now_iso

        if self.last_seq is not None:
            expected = (self.last_seq + 1) % 65536
            if pkt.seq != expected:
                gap = (pkt.seq - expected) % 65536
                if gap < 1000:
                    self.packet_loss += gap
        self.last_seq = pkt.seq

        self.total_packets += 1
        self.total_uart_bytes += pkt.adaptive.uart_frame_bytes
        self.total_http_bytes += pkt.adaptive.http_payload_bytes
        self.elapsed_ms_total += pkt.adaptive.report_interval_ms
        self.fixed_baseline_packets = max(
            self.total_packets, self.elapsed_ms_total // FIXED_BASELINE_INTERVAL_MS
        )
        avg_uart_bytes = self.total_uart_bytes / self.total_packets
        self.fixed_baseline_bytes = int(round(self.fixed_baseline_packets * avg_uart_bytes))

        self.invalid_packets = pkt.health.invalid_packets
        self.reconnections = pkt.health.reconnections
        self.last_rx_iso = now_iso

        if pkt.machine_state == "ANOMALY":
            self.total_anomalies += 1

        self.latest = record
        self.history.append(record)

        if pkt.machine_state in ("WARNING", "ANOMALY", "SENSOR_ERROR"):
            self.alerts.appendleft({
                "timestamp": now_iso,
                "condition": pkt.machine_state,
                "severity": pkt.severity,
                "rms_g": pkt.sensors.features.rms_g,
                "peak_g": pkt.sensors.features.peak_g,
                "temp_ambient_c": pkt.sensors.temp_ambient_c,
                "anomaly_score": pkt.anomaly_score,
                "ai_engine": pkt.ai_engine,
                "data_source": pkt.data_source,
            })

        return self.build_snapshot(record)

    def bandwidth_reduction_pct(self) -> float:
        if self.fixed_baseline_bytes <= 0:
            return 0.0
        reduction = (1.0 - (self.total_uart_bytes / self.fixed_baseline_bytes)) * 100.0
        return round(max(0.0, reduction), 1)

    def build_snapshot(self, latest: Optional[dict] = None) -> dict:
        return {
            "latest": latest or self.latest,
            "stats": {
                "total_packets": self.total_packets,
                "total_bytes": self.total_uart_bytes,
                "total_http_bytes": self.total_http_bytes,
                "fixed_baseline_packets": self.fixed_baseline_packets,
                "fixed_baseline_bytes": self.fixed_baseline_bytes,
                "bandwidth_reduction_pct": self.bandwidth_reduction_pct(),
                "total_anomalies": self.total_anomalies,
                "packet_loss": self.packet_loss,
                "invalid_packets": self.invalid_packets,
                "reconnections": self.reconnections,
                "last_rx_iso": self.last_rx_iso,
            },
        }


store = SystemStore()
app = FastAPI(title="Machine Fault Detection Dashboard", version="1.1.0")


class ConnectionManager:
    def __init__(self) -> None:
        self.active: Set[WebSocket] = set()

    async def connect(self, ws: WebSocket) -> None:
        await ws.accept()
        self.active.add(ws)

    def disconnect(self, ws: WebSocket) -> None:
        self.active.discard(ws)

    async def broadcast(self, message: dict) -> None:
        dead: List[WebSocket] = []
        data = json.dumps(message)
        for ws in self.active:
            try:
                await ws.send_text(data)
            except Exception:
                dead.append(ws)
        for ws in dead:
            self.disconnect(ws)


ws_manager = ConnectionManager()


@app.post("/api/telemetry")
async def receive_telemetry(packet: TelemetryPacket) -> dict:
    snapshot = store.ingest(packet)
    await ws_manager.broadcast({"type": "telemetry", "payload": snapshot})
    return {"status": "ok", "seq": packet.seq, "received_at": snapshot["stats"]["last_rx_iso"]}


@app.get("/api/state")
async def get_state() -> dict:
    return {
        "snapshot": store.build_snapshot(),
        "history": list(store.history),
        "alerts": list(store.alerts),
    }


@app.post("/api/reset")
async def reset_data() -> dict:
    store.reset()
    await ws_manager.broadcast({"type": "reset", "payload": store.build_snapshot()})
    return {"status": "reset"}


@app.get("/api/export/telemetry.csv")
async def export_telemetry_csv() -> StreamingResponse:
    buf = io.StringIO()
    writer = csv.writer(buf)
    writer.writerow([
        "received_at", "timestamp_ms", "seq", "data_source", "ai_engine",
        "score_type", "machine_state", "anomaly_score",
        "mpu6050_status", "dht11_status",
        "accel_x_g", "accel_y_g", "accel_z_g",
        "rms_g", "peak_g", "crest_factor", "temp_ambient_c", "humidity_pct",
        "sampling_rate_hz", "report_interval_ms", "uart_frame_bytes", "http_payload_bytes"
    ])
    for r in store.history:
        s = r["sensors"]
        f = s["features"]
        a = r["adaptive"]
        writer.writerow([
            r["received_at"], r["timestamp_ms"], r["seq"], r["data_source"],
            r["ai_engine"], r["score_type"], r["machine_state"], r["anomaly_score"],
            s["mpu6050_status"], s["dht11_status"],
            s["accel_x_g"], s["accel_y_g"], s["accel_z_g"],
            f["rms_g"], f["peak_g"], f["crest_factor"],
            s["temp_ambient_c"], s["humidity_pct"],
            a["sampling_rate_hz"], a["report_interval_ms"],
            a["uart_frame_bytes"], a["http_payload_bytes"]
        ])
    buf.seek(0)
    return StreamingResponse(
        iter([buf.getvalue()]),
        media_type="text/csv",
        headers={"Content-Disposition": "attachment; filename=telemetry_export.csv"},
    )


@app.get("/api/export/alerts.csv")
async def export_alerts_csv() -> StreamingResponse:
    buf = io.StringIO()
    writer = csv.writer(buf)
    writer.writerow([
        "timestamp", "condition", "severity", "rms_g", "peak_g",
        "temp_ambient_c", "anomaly_score", "ai_engine", "data_source"
    ])
    for a in store.alerts:
        writer.writerow([
            a["timestamp"], a["condition"], a["severity"], a["rms_g"],
            a["peak_g"], a["temp_ambient_c"], a["anomaly_score"],
            a["ai_engine"], a["data_source"]
        ])
    buf.seek(0)
    return StreamingResponse(
        iter([buf.getvalue()]),
        media_type="text/csv",
        headers={"Content-Disposition": "attachment; filename=alerts_export.csv"},
    )


@app.websocket("/ws")
async def websocket_endpoint(ws: WebSocket) -> None:
    await ws_manager.connect(ws)
    try:
        await ws.send_text(json.dumps({
            "type": "init",
            "payload": {
                "snapshot": store.build_snapshot(),
                "history": list(store.history),
                "alerts": list(store.alerts),
            },
        }))
        while True:
            await ws.receive_text()
    except WebSocketDisconnect:
        ws_manager.disconnect(ws)


if FRONTEND_DIR.exists():
    app.mount("/static", StaticFiles(directory=str(FRONTEND_DIR)), name="static")


@app.get("/")
async def index() -> FileResponse:
    idx = FRONTEND_DIR / "index.html"
    if not idx.exists():
        raise HTTPException(status_code=404, detail="Frontend not found")
    return FileResponse(str(idx))
