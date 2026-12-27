import argparse
import time
from pathlib import Path

import serial


def main() -> None:
    parser = argparse.ArgumentParser(description="Capture ESP32 UART output to a file")
    parser.add_argument("--port", default="COM7")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--seconds", type=float, default=20.0)
    parser.add_argument("--output", required=True)
    args = parser.parse_args()

    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    deadline = time.monotonic() + args.seconds
    captured = bytearray()

    with serial.Serial(args.port, args.baud, timeout=0.2) as port:
        while time.monotonic() < deadline:
            captured.extend(port.read(port.in_waiting or 1))

    output.write_bytes(captured)
    text = captured.decode("utf-8", errors="replace")
    print(text)
    print(f"CAPTURED_BYTES={len(captured)}")
    print(f"LOG_FILE={output.resolve()}")


if __name__ == "__main__":
    main()
