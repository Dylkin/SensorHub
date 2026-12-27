import sys
import time
from pathlib import Path

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM7"
output = Path(__file__).with_name("boot-com7.log")
ser = serial.Serial(port, 115200, timeout=0.2)
chunks = []
try:
    ser.dtr = False
    ser.rts = True
    time.sleep(0.1)
    ser.rts = False
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        data = ser.read(4096)
        if data:
            chunks.append(data)
finally:
    ser.close()

raw = b"".join(chunks)
output.write_bytes(raw)
sys.stdout.buffer.write(raw)
print(f"\n--- Captured {len(raw)} bytes to {output} ---")
