import serial
import sys

PORT = "COM4"
BAUD = 115200
BUFFER_SIZE = 256
EXPECTED_COLS = BUFFER_SIZE * 3  # 768 values per line
NUM_LINES = 30                   # Increase to 50-100 if you want more buffers

out_file = sys.argv[1] if len(sys.argv) > 1 else "normal.csv"

def is_valid_line(line: str) -> bool:
    parts = line.strip().split()
    if len(parts) != EXPECTED_COLS:
        return False
    try:
        for p in parts:
            float(p)
        return True
    except ValueError:
        return False

ser = serial.Serial(PORT, BAUD, timeout=10)
print(f"Listening on {PORT} -> saving {NUM_LINES} clean buffers to {out_file} ...")
print("(Each line takes ~2.56s at 100 Hz; ESP32 boot messages will be skipped.)")

saved = 0
with open(out_file, "w") as f:
    while saved < NUM_LINES:
        raw = ser.readline().decode("utf-8", errors="ignore").strip()
        if is_valid_line(raw):
            f.write(raw + "\n")
            saved += 1
            print(f"Captured {saved}/{NUM_LINES}")
        elif raw:
            print(f"Skipped non-data line: {raw[:50]}...")

ser.close()
print(f"Done! Saved {saved} buffers to {out_file}")
