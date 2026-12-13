#!/usr/bin/env python3
"""Upload a local file to /sd/pocketradio/<rel_path> over USB-Serial-JTAG
using pr_put_begin / pr_put_b64 / pr_put_end with 512-byte raw chunks and CRC32 check.
"""

from __future__ import annotations

import argparse
import base64
import sys
import time
import zlib
from pathlib import Path

import serial


def read_ack(ser: serial.Serial, prefix: str, timeout_s: float = 10.0) -> str:
    deadline = time.time() + timeout_s
    last_lines: list[str] = []
    while time.time() < deadline:
        raw = ser.readline()
        if not raw:
            continue
        s = raw.decode("utf-8", errors="replace").strip()
        if not s:
            continue
        last_lines.append(s)
        if len(last_lines) > 8:
            last_lines.pop(0)
        if s.startswith(prefix):
            return s
        if s.startswith("@PUT_ERR"):
            raise RuntimeError(f"Device error: {s}")
    raise TimeoutError(f"Timed out waiting for {prefix} (recent: {last_lines!r})")


def main() -> int:
    parser = argparse.ArgumentParser(description="Chunked serial uploader to /sd/pocketradio/<rel>")
    parser.add_argument("--port", default="/dev/ttyACM0", help="Serial port path")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate")
    parser.add_argument("--chunk-size", type=int, default=256, help="Raw chunk size in bytes (default 256)")
    parser.add_argument("--src", type=Path, required=True, help="Local source file path")
    parser.add_argument("--rel", required=True, help="Relative path under /sd/pocketradio/")
    args = parser.parse_args()

    data = args.src.read_bytes()
    total = len(data)
    crc = zlib.crc32(data) & 0xFFFFFFFF

    ser = serial.Serial(args.port, args.baud, timeout=0.2, write_timeout=2.0)
    try:
        ser.write(b"\n")
        ser.flush()
        time.sleep(0.05)
        ser.reset_input_buffer()
        ser.write(f"pr_put_begin {args.rel} {total}\n".encode("ascii"))
        ser.flush()
        ack0 = read_ack(ser, "@PUT_ACK", timeout_s=10.0)
        if not ack0.startswith("@PUT_ACK 0"):
            raise RuntimeError(f"Unexpected begin ack: {ack0}")

        offset = 0
        while offset < total:
            raw_chunk = data[offset : offset + args.chunk_size]
            b64 = base64.b64encode(raw_chunk).decode("ascii")
            ser.write(f"pr_put_b64 {b64}\n".encode("ascii"))
            ser.flush()
            ack = read_ack(ser, "@PUT_ACK", timeout_s=10.0)
            offset += len(raw_chunk)
            if ack != f"@PUT_ACK {offset}":
                raise RuntimeError(f"Offset mismatch: expected @PUT_ACK {offset}, got {ack!r}")

        ser.write(f"pr_put_end {crc:08x}\n".encode("ascii"))
        ser.flush()
        done = read_ack(ser, "@PUT_DONE", timeout_s=10.0)
        print(f"Uploaded {args.src} -> /sd/pocketradio/{args.rel}: {done}", flush=True)
    finally:
        ser.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
