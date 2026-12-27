import sys
import time
from pathlib import Path

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM7"
duration = float(sys.argv[2]) if len(sys.argv) > 2 else 75.0
output = Path(__file__).with_name("live-com7.log")
keywords = (
    "MQTT", "mqtt", "SNTP", "WIFI_MANAGER", "Wi-Fi", "WiFi",
    "Guru", "assert", "WDT", "watchdog", "reset", "ESP_ERR",
)

ser = serial.Serial()
ser.port = port
ser.baudrate = 115200
ser.timeout = 0.2
ser.dtr = False
ser.rts = False
ser.open()
ser.reset_input_buffer()
chunks = []
try:
    deadline = time.monotonic() + duration
    while time.monotonic() < deadline:
        data = ser.read(4096)
        if data:
            chunks.append(data)
finally:
    ser.close()

raw = b"".join(chunks)
output.write_bytes(raw)
for line in raw.decode("utf-8", errors="replace").splitlines():
    if any(keyword in line for keyword in keywords):
        print(line)
print(f"\n--- Captured {len(raw)} bytes to {output}; no reset signals were sent ---")
