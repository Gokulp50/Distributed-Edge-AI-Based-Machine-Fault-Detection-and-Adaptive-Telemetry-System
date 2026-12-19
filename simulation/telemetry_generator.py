import math
import random
import struct
from typing import Dict, List, Optional, Tuple


SYNC_BYTES = b"\xAA\x55"
MAX_PAYLOAD_LEN = 512


def crc16_ccitt_false(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def build_uart_frame(msg_type: int, seq: int, timestamp_ms: int, payload: bytes) -> bytes:
    if len(payload) > MAX_PAYLOAD_LEN:
        raise ValueError(f"Payload exceeds {MAX_PAYLOAD_LEN} bytes")
    header = struct.pack("<BBHIH", 0x01, msg_type, seq & 0xFFFF, timestamp_ms & 0xFFFFFFFF, len(payload))
    body = header + payload
    crc = crc16_ccitt_false(body)
    return SYNC_BYTES + body + struct.pack("<H", crc)


def parse_uart_frame(raw: bytes) -> Optional[dict]:
    """Validates framing, length, and CRC-16. Returns None on any invalid packet."""
    if len(raw) < 14 or raw[:2] != SYNC_BYTES:
        return None
    version, msg_type, seq, ts_ms, payload_len = struct.unpack("<BBHIH", raw[2:12])
    if version != 0x01 or payload_len > MAX_PAYLOAD_LEN:
        return None
    expected_total = 14 + payload_len
    if len(raw) != expected_total:
        return None
    body = raw[2 : 12 + payload_len]
    rx_crc = struct.unpack("<H", raw[12 + payload_len : expected_total])[0]
    if crc16_ccitt_false(body) != rx_crc:
        return None
    return {
        "protocol_version": version,
        "msg_type": msg_type,
        "seq": seq,
        "timestamp_ms": ts_ms,
        "payload": raw[12 : 12 + payload_len],
        "uart_frame_bytes": expected_total,
    }


def compute_features(samples: List[float]) -> Dict[str, float]:
    n = len(samples)
    mean = sum(samples) / n
    rms = math.sqrt(sum(x * x for x in samples) / n)
    variance = sum((x - mean) ** 2 for x in samples) / n
    std = math.sqrt(variance)
    peak = max(abs(x) for x in samples)
    crest = peak / rms if rms > 1e-6 else 0.0
    return {
        "rms_g": round(rms, 4),
        "mean_g": round(mean, 4),
        "std_g": round(std, 4),
        "peak_g": round(peak, 4),
        "crest_factor": round(crest, 3),
    }


def generate_window(regime: str, window_size: int = 32) -> Tuple[List[float], List[float], List[float], bool]:
    if regime == "SENSOR_ERROR":
        return [0.0], [0.0], [0.0], True
    if regime == "NORMAL":
        amp, noise = 0.12, 0.04
    elif regime == "WARNING":
        amp, noise = 0.42, 0.12
    else:
        amp, noise = 0.95, 0.25

    xs, ys, zs = [], [], []
    for i in range(window_size):
        t = i / window_size * 2 * math.pi
        xs.append(round(amp * math.sin(t) + random.gauss(0, noise), 4))
        ys.append(round(amp * 0.8 * math.cos(t) + random.gauss(0, noise), 4))
        zs.append(round(1.0 + amp * 0.6 * math.sin(2 * t) + random.gauss(0, noise), 4))
    return xs, ys, zs, False
