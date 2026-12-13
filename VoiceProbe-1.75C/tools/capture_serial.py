#!/usr/bin/env python
"""Continuously capture the ESP32-S3 USB-Serial-JTAG console log.

Usage:
    python tools/capture_serial.py --port COM9 [--duration 0]

Writes the full raw log to logs/serial_<timestamp>.log and echoes
interesting event lines ([WAKE]/[CMD]/[TIMEOUT]/[ACT]/[MEM]/[RMS])
to stdout so a supervising agent can watch them live.

duration = 0 (default) means run until the process is stopped.
The script reconnects automatically if the USB CDC port disappears
during a device reset.
"""

import argparse
import datetime
import pathlib
import sys
import time

try:
    import serial
except ImportError:
    print("pyserial not available; use the ESP-IDF venv python.exe")
    sys.exit(2)

ROOT = pathlib.Path(__file__).resolve().parent.parent
LOG_DIR = ROOT / "logs"
EVENT_TAGS = ("[WAKE]", "[CMD]", "[TIMEOUT]", "[ACT]", "[MEM]", "[RMS]", "[RAW]", "[STAT]")


def open_port(port: str, baud: int):
    s = serial.Serial(port, baud, timeout=0.4)
    # Keep both control lines low: on USB-Serial-JTAG, toggling them resets the chip.
    s.dtr = False
    s.rts = False
    return s


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM9")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--duration", type=float, default=0.0,
                    help="seconds to capture; 0 = until stopped")
    ap.add_argument("--out", default=None)
    args = ap.parse_args()

    LOG_DIR.mkdir(exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    out = pathlib.Path(args.out) if args.out else LOG_DIR / f"serial_{stamp}.log"
    out.parent.mkdir(parents=True, exist_ok=True)

    print(f"[capture] port={args.port} baud={args.baud} out={out}", flush=True)
    deadline = time.time() + args.duration if args.duration > 0 else None

    with out.open("w", encoding="utf-8", buffering=1) as f:
        f.write(f"# VoiceProbe serial capture {stamp} port={args.port}\n")
        pending = b""
        while deadline is None or time.time() < deadline:
            try:
                s = open_port(args.port, args.baud)
            except Exception as e:  # port busy / phantom during reset
                print(f"[capture] waiting for {args.port}: {e}", flush=True)
                time.sleep(1.0)
                continue

            print(f"[capture] connected to {args.port}", flush=True)
            try:
                while deadline is None or time.time() < deadline:
                    try:
                        chunk = s.read(4096)
                    except Exception as e:
                        print(f"[capture] read error: {e}", flush=True)
                        break
                    if not chunk:
                        continue
                    pending += chunk
                    while b"\n" in pending:
                        line, pending = pending.split(b"\n", 1)
                        text = line.decode("utf-8", errors="replace").rstrip("\r")
                        f.write(text + "\n")
                        if any(tag in text for tag in EVENT_TAGS) or "panic" in text.lower():
                            try:
                                print(text, flush=True)
                            except UnicodeEncodeError:
                                print(text.encode("utf-8", "replace").decode("ascii", "replace"),
                                      flush=True)
            finally:
                try:
                    s.close()
                except Exception:
                    pass
            time.sleep(0.5)

    print("[capture] finished", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
