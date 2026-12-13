#!/usr/bin/env python3
"""
Controllable local HTTP MP3 streaming test server for Pocket Radio OS Stage 4 cloud tests.
Generates a real valid MP3 bitstream via ffmpeg (440 Hz + 880 Hz dual-tone, 44.1 kHz, 128 kbps)
and serves deterministic test endpoints:
  /normal        - continuous valid MP3 stream (audio/mpeg)
  /icy           - valid MP3 stream with icy-metaint=4096 and embedded StreamTitle
  /drop_once     - drops connection after 6 KB on first request, succeeds on reconnect
  /truncated     - sends 3 KB then closes cleanly
  /corrupt       - injects 2 KB of random garbage between valid MP3 frames
  /slow_timeout  - hangs without sending body (tests read timeout)
  /bad_type      - returns Content-Type: audio/aacp
  /err404        - returns HTTP 404
  /err500        - returns HTTP 500
"""
import http.server
import os
import socketserver
import subprocess
import sys
import threading
import time

MP3_CACHE = b""
DROP_COUNTER = {"count": 0}
LOCK = threading.Lock()


def build_test_mp3(duration_sec: int = 4) -> bytes:
    cmd = [
        "ffmpeg", "-hide_banner", "-loglevel", "error",
        "-f", "lavfi", "-i", f"sine=frequency=440:sample_rate=44100:duration={duration_sec}",
        "-f", "lavfi", "-i", f"sine=frequency=660:sample_rate=44100:duration={duration_sec}",
        "-filter_complex", "amix=inputs=2:duration=first,volume=0.5",
        "-c:a", "libmp3lame", "-b:a", "128k", "-ac", "2", "-ar", "44100",
        "-f", "mp3", "pipe:1",
    ]
    res = subprocess.run(cmd, capture_output=True, check=True)
    return res.stdout


class RadioMockHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass  # Keep stdout clean for automated test runner

    def do_GET(self):
        path = self.path.split("?")[0]
        if path == "/err404":
            self.send_response(404)
            self.send_header("Content-Length", "9")
            self.end_headers()
            self.wfile.write(b"Not Found")
            return

        if path == "/err500":
            self.send_response(500)
            self.send_header("Content-Length", "12")
            self.end_headers()
            self.wfile.write(b"Server Error")
            return

        if path == "/bad_type":
            self.send_response(200)
            self.send_header("Content-Type", "audio/aacp")
            self.send_header("Content-Length", "16")
            self.end_headers()
            self.wfile.write(b"\xff\xf1\x50\x80" * 4)
            return

        if path == "/slow_timeout":
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            self.end_headers()
            time.sleep(3.5)
            return

        if path == "/truncated":
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            self.send_header("Content-Length", "3072")
            self.end_headers()
            self.wfile.write(MP3_CACHE[:3072])
            return

        if path == "/corrupt":
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            payload = MP3_CACHE[:8192] + bytes([0xAA, 0x55, 0x13, 0x37] * 512) + MP3_CACHE[8192:24576]
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return

        if path == "/drop_once":
            with LOCK:
                DROP_COUNTER["count"] += 1
                c = DROP_COUNTER["count"]
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            if c == 1:
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(MP3_CACHE[:4096])
                self.wfile.flush()
                return
            payload = MP3_CACHE[:24576]
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return

        if path == "/icy":
            metaint = 4096
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            self.send_header("icy-metaint", str(metaint))
            self.send_header("icy-name", "PocketRadio Mock FM")
            self.send_header("Connection", "close")
            self.end_headers()

            meta_str = b"StreamTitle='Night Jazz - Test Track';"
            pad_len = ((len(meta_str) + 15) // 16) * 16
            meta_block = bytes([pad_len // 16]) + meta_str.ljust(pad_len, b"\x00")

            data = MP3_CACHE[:32768]
            off = 0
            idx = 0
            while off < len(data):
                chunk = data[off:off + metaint]
                self.wfile.write(chunk)
                off += len(chunk)
                if len(chunk) == metaint:
                    if idx == 0:
                        self.wfile.write(meta_block)
                    else:
                        self.wfile.write(b"\x00")
                    idx += 1
            self.wfile.flush()
            return

        if path == "/normal":
            self.send_response(200)
            self.send_header("Content-Type", "audio/mpeg")
            payload = MP3_CACHE[:32768]
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
            return

        self.send_response(404)
        self.end_headers()


class ThreadedHTTPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    global MP3_CACHE
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 18765
    MP3_CACHE = build_test_mp3(4)
    server = ThreadedHTTPServer(("127.0.0.1", port), RadioMockHandler)
    print(f"RADIO_MOCK_READY port={port} mp3_bytes={len(MP3_CACHE)}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
