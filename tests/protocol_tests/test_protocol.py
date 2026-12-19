import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "simulation"))
from telemetry_generator import build_uart_frame, crc16_ccitt_false, parse_uart_frame


def test_valid_frame_roundtrip():
    payload = b"hello_edge_ai"
    frame = build_uart_frame(msg_type=0x20, seq=17, timestamp_ms=123456, payload=payload)
    parsed = parse_uart_frame(frame)
    assert parsed is not None
    assert parsed["msg_type"] == 0x20
    assert parsed["seq"] == 17
    assert parsed["timestamp_ms"] == 123456
    assert parsed["payload"] == payload
    assert parsed["uart_frame_bytes"] == 14 + len(payload)


def test_corrupted_crc_rejected():
    frame = bytearray(build_uart_frame(msg_type=0x20, seq=1, timestamp_ms=10, payload=b"abc"))
    frame[-1] ^= 0xFF
    assert parse_uart_frame(bytes(frame)) is None


def test_bad_sync_rejected():
    frame = bytearray(build_uart_frame(msg_type=0x20, seq=1, timestamp_ms=10, payload=b"abc"))
    frame[0] = 0x00
    assert parse_uart_frame(bytes(frame)) is None


def test_crc16_known_vector():
    # Standard CCITT-FALSE check value for ASCII "123456789" is 0x29B1
    assert crc16_ccitt_false(b"123456789") == 0x29B1
