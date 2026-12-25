"""Record mixed sensor/IR serial output without intentionally resetting ESP32."""

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import time

import serial


def timestamp():
    return datetime.now(timezone.utc).isoformat()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--seconds", type=float, default=1200)
    args = parser.parse_args()
    if args.seconds <= 0:
        parser.error("--seconds must be positive")
    args.output_dir.mkdir(parents=True, exist_ok=True)

    # Set control lines before opening; toggling DTR/RTS can reset the board.
    connection = serial.Serial(port=None, baudrate=115200, timeout=1)
    connection.dtr = False
    connection.rts = False
    connection.port = args.port
    capture = None

    with (args.output_dir / "serial.log").open("a", encoding="utf-8") as log, (
        args.output_dir / "captures.jsonl"
    ).open("a", encoding="utf-8") as captures:

        def save_capture(complete):
            text = "\n".join(capture["lines"])
            record = {
                "host_received_at": capture["host_received_at"],
                "complete": complete,
                "capture_text": text,
            }
            for field, pattern in {
                "capture_sequence": r"capture_sequence=(\d+)",
                "protocol": r"^protocol=(.*)$",
                "bits": r"\bbits=(\d+)",
                "overflow": r"\boverflow=(true|false)",
                "state_hex": r"^state_hex=(.*)$",
                "interpretation": r"^interpretation=(.*)$",
            }.items():
                match = re.search(pattern, text, re.MULTILINE)
                if match:
                    value = match.group(1)
                    record[field] = (
                        int(value) if field in {"bits", "capture_sequence"}
                        else value == "true" if field == "overflow"
                        else value
                    )
            captures.write(json.dumps(record, ensure_ascii=False) + "\n")
            captures.flush()
            print(
                f"capture={record.get('capture_sequence')} "
                f"protocol={record.get('protocol')} bits={record.get('bits')} "
                f"overflow={record.get('overflow')} complete={complete}",
                flush=True,
            )

        try:
            connection.open()
            print(f"Serial capture open: {args.port}, 115200", flush=True)
            deadline = time.monotonic() + args.seconds
            while time.monotonic() < deadline:
                line = connection.readline().decode("utf-8", errors="replace").rstrip("\r\n")
                if not line:
                    continue
                log.write(f"{timestamp()} {line}\n")
                log.flush()
                if line == "IR_CAPTURE_BEGIN":
                    if capture is not None:
                        save_capture(False)
                    capture = {"host_received_at": timestamp(), "lines": []}
                if capture is not None:
                    capture["lines"].append(line)
                if line == "IR_CAPTURE_END" and capture is not None:
                    save_capture(True)
                    capture = None
        except KeyboardInterrupt:
            pass
        finally:
            if capture is not None:
                save_capture(False)
            connection.close()
            print("Serial capture closed; firmware and collection continue running", flush=True)


if __name__ == "__main__":
    main()
