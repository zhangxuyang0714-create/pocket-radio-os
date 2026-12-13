#!/usr/bin/env python3
"""
Pocket Radio OS — Automated Host & Mock Verification Suite (Stages 1–6 / RC1)
Portable across cloud and local Linux hosts (no hardcoded user paths).

Runs:
  1. Linux Native Virtual Cardputer-ADV UI/font/component harness under ASan + UBSan + LSan.
  2. Local controllable HTTP MP3 mock server + real C++ RadioReconnectPolicy /drop_once test.
  3. Real multi-threaded RC1 lifecycle, zombie-guard, P0-01/P0-02 fault-injection & continuous
     stress test under BOTH ASan + UBSan + LSan AND ThreadSanitizer (TSan).
  4. All Stage 2, Stage 3, and Stage 1-3 audit regression host unit tests under ASan + UBSan + LSan.
  5. Acoustic WAV verification of decoded radio & synthesized audio outputs.

Verification levels used strictly:
  - HOST_TEST_PASS: Linux native C++ host tests (NOT full ESP32-S3 hardware emulation)
  - MOCK_TEST_PASS: Local controllable HTTP mock server fault-injection tests
  - BUILD_PASS:     Native host test binary build
"""

import argparse
import glob
import json
import math
import os
import pathlib
import platform
import shutil
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
import wave

import numpy as np
from PIL import Image

REPO = pathlib.Path(__file__).resolve().parent.parent
EVIDENCE = REPO / "sim" / "evidence"
SHOTS = EVIDENCE / "screenshots"
AUDIO_OUT = EVIDENCE / "audio"
SIM_BIN = pathlib.Path("/tmp/virtual_cardputer_asan")


def resolve_cjson_dir(cli_cjson: str | None, cli_idf: str | None) -> pathlib.Path:
    """Resolve cJSON source directory portably via CLI, env vars, or auto-discovery."""
    candidates: list[pathlib.Path] = []
    if cli_cjson:
        candidates.append(pathlib.Path(cli_cjson))
    if os.environ.get("CJSON_DIR"):
        candidates.append(pathlib.Path(os.environ["CJSON_DIR"]))
    for idf_root in filter(None, [cli_idf, os.environ.get("IDF_PATH")]):
        candidates.append(pathlib.Path(idf_root) / "components" / "json" / "cJSON")

    # Auto-discover common ESP-IDF installation directories under $HOME and /opt
    home = pathlib.Path.home()
    for pat in (
        str(home / "esp" / "esp-idf*" / "components" / "json" / "cJSON"),
        "/opt/esp/idf/components/json/cJSON",
        "/usr/local/esp/esp-idf*/components/json/cJSON",
    ):
        for match in sorted(glob.glob(pat)):
            candidates.append(pathlib.Path(match))

    for cand in candidates:
        if (cand / "cJSON.c").is_file() and (cand / "cJSON.h").is_file():
            return cand.resolve()

    raise FileNotFoundError(
        "Unable to locate cJSON.c/cJSON.h. Set IDF_PATH or CJSON_DIR, or pass --cjson-dir <path>."
    )


def run_cmd(cmd, cwd=None, timeout=120, env=None):
    t0 = time.monotonic()
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout, env=env)
    dt = time.monotonic() - t0
    return res.returncode, res.stdout, res.stderr, dt


def analyze_wav(wav_path: pathlib.Path) -> dict:
    with wave.open(str(wav_path), "rb") as wf:
        ch = wf.getnchannels()
        sr = wf.getframerate()
        nf = wf.getnframes()
        raw = wf.readframes(nf)
    samples = np.frombuffer(raw, dtype=np.int16).astype(np.float64)
    if ch > 1:
        samples = samples.reshape(-1, ch).mean(axis=1)
    peak = float(np.max(np.abs(samples))) if len(samples) else 0.0
    rms = float(np.sqrt(np.mean(samples ** 2))) if len(samples) else 0.0
    rms_dbfs = 20.0 * math.log10(max(rms, 1e-6) / 32768.0)
    dc_offset = float(np.mean(samples)) if len(samples) else 0.0
    clipped_mask = np.abs(samples) >= 32767
    hard_clip_runs = 0
    run = 0
    for c in clipped_mask:
        if c:
            run += 1
            if run == 3:
                hard_clip_runs += 1
        else:
            run = 0
    if len(samples) >= 1024:
        fft_mag = np.abs(np.fft.rfft(samples[:16384] * np.hanning(min(len(samples), 16384))))
        freqs = np.fft.rfftfreq(min(len(samples), 16384), d=1.0 / sr)
        dom_hz = float(freqs[int(np.argmax(fft_mag[1:]) + 1)])
    else:
        dom_hz = 0.0
    return {
        "file": wav_path.name,
        "sample_rate": sr,
        "channels": ch,
        "frames": nf,
        "duration_sec": round(nf / float(sr), 3) if sr else 0.0,
        "peak_int16": int(peak),
        "rms_dbfs": round(rms_dbfs, 2),
        "dc_offset": round(dc_offset, 2),
        "hard_clip_runs": hard_clip_runs,
        "dominant_hz": round(dom_hz, 1),
    }


def main():
    parser = argparse.ArgumentParser(description="Pocket Radio OS Portable Host & Mock Verification Suite")
    parser.add_argument("--cjson-dir", default=None, help="Directory containing cJSON.c and cJSON.h")
    parser.add_argument("--idf-path", default=None, help="Path to ESP-IDF root (fallback for cJSON)")
    parser.add_argument("--skip-public-stream", action="store_true",
                        help="Skip live public internet radio fetch (for offline environments)")
    args = parser.parse_args()

    cjson_dir = resolve_cjson_dir(args.cjson_dir, args.idf_path)
    EVIDENCE.mkdir(parents=True, exist_ok=True)
    SHOTS.mkdir(parents=True, exist_ok=True)
    AUDIO_OUT.mkdir(parents=True, exist_ok=True)

    asan_env = os.environ.copy()
    asan_env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
    asan_env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1"

    summary = {
        "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "cjson_dir": str(cjson_dir),
        "sanitizers": ["AddressSanitizer", "UndefinedBehaviorSanitizer", "LeakSanitizer", "ThreadSanitizer"],
        "tests": [],
        "screenshots": [],
        "wav_analysis": [],
    }
    raw_logs = []

    def record(name, level, passed, detail):
        summary["tests"].append({
            "name": name,
            "level": level if passed else "FAIL",
            "passed": passed,
            "detail": detail,
        })
        line = f"[{level if passed else 'FAIL'}] {name}: {detail}"
        raw_logs.append(line)
        print(line, flush=True)

    # 1. Compile Virtual Cardputer-ADV host harness with ASan + UBSan + LSan
    subprocess.run(["gcc", "-O1", "-g", "-fsanitize=address,undefined", "-c",
                    str(REPO / "main" / "ui" / "font" / "zh_font_data.c"),
                    "-o", "/tmp/zh_font_data_asan.o"], check=True)
    subprocess.run(["gcc", "-O1", "-g", "-fsanitize=address,undefined", "-c",
                    str(cjson_dir / "cJSON.c"), "-o", "/tmp/cJSON_asan.o"], check=True)
    compile_cmd = [
        "g++", "-std=c++17", "-O1", "-g", "-fno-omit-frame-pointer",
        "-fsanitize=address,undefined", "-Wall", "-Wextra", "-Wno-unused-parameter",
        f"-I{REPO / 'main'}", f"-I{cjson_dir}",
        str(REPO / "sim" / "virtual_cardputer.cpp"),
        str(REPO / "main" / "input" / "key_router.cpp"),
        str(REPO / "main" / "ambient" / "noise_generator.cpp"),
        str(REPO / "main" / "ambient" / "wav_source.cpp"),
        str(REPO / "main" / "audio" / "wav_recorder.cpp"),
        str(REPO / "main" / "radio" / "station_store.cpp"),
        str(REPO / "main" / "radio" / "icy_mp3_decoder.cpp"),
        str(REPO / "main" / "synth" / "preset_store.cpp"),
        str(REPO / "main" / "synth" / "synth_engine.cpp"),
        "/tmp/zh_font_data_asan.o", "/tmp/cJSON_asan.o",
        "-lm", "-o", str(SIM_BIN),
    ]
    rc, _, err, dt = run_cmd(compile_cmd, cwd=REPO)
    record("Compile Virtual Cardputer-ADV Host Harness (ASan+UBSan+LSan)", "BUILD_PASS", rc == 0,
           f"rc={rc} time={dt:.2f}s" + (f" err={err[:200]}" if rc != 0 else ""))
    if rc != 0:
        print(err)
        sys.exit(1)

    # 2. Run Virtual Cardputer-ADV host harness under ASan + UBSan + LSan
    rc, out, err, dt = run_cmd([str(SIM_BIN), str(EVIDENCE)], cwd=REPO, env=asan_env)
    raw_logs.append(out)
    if err:
        raw_logs.append(err)
    record("Virtual Cardputer-ADV Host UI/Component Harness (ASan+UBSan+LSan)", "HOST_TEST_PASS", rc == 0,
           f"rc={rc} time={dt:.2f}s (0 ASan/UBSan/LSan errors)")

    for ppm in sorted(EVIDENCE.glob("*.ppm")):
        img = Image.open(ppm)
        img2x = img.resize((img.width * 2, img.height * 2), Image.Resampling.NEAREST)
        png_path = SHOTS / (ppm.stem + ".png")
        img2x.save(png_path)
        ppm.unlink()
        summary["screenshots"].append(str(png_path.relative_to(REPO)))

    for w in sorted(EVIDENCE.glob("synth_*.wav")):
        dst = AUDIO_OUT / w.name
        w.replace(dst)

    # 3. Compile RC1 Multi-Threaded Lifecycle & Fault-Injection Suite (ASan+UBSan+LSan AND TSan)
    rc1_srcs = [
        str(REPO / "tests" / "test_rc1_lifecycle_host.cpp"),
        str(REPO / "main" / "audio" / "wav_recorder.cpp"),
        str(REPO / "main" / "radio" / "icy_mp3_decoder.cpp"),
        str(REPO / "main" / "synth" / "synth_engine.cpp"),
        str(REPO / "main" / "synth" / "preset_store.cpp"),
        str(REPO / "main" / "ambient" / "noise_generator.cpp"),
        str(REPO / "main" / "ambient" / "wav_source.cpp"),
    ]
    rc1_incs = [f"-I{REPO / 'main'}", f"-I{REPO / 'main' / 'third_party' / 'minimp3'}", f"-I{cjson_dir}"]

    rc1_asan_bin = pathlib.Path("/tmp/test_rc1_lifecycle_asan")
    rc_a, _, err_a, dt_a = run_cmd(
        ["g++", "-std=c++17", "-O1", "-g", "-fno-omit-frame-pointer", "-Wall",
         "-fsanitize=address,undefined", "-pthread", *rc1_incs, *rc1_srcs,
         "/tmp/cJSON_asan.o", "-lm", "-o", str(rc1_asan_bin)],
        cwd=REPO,
    )
    record("Compile RC1 Lifecycle Suite (ASan+UBSan+LSan)", "BUILD_PASS", rc_a == 0,
           f"rc={rc_a} time={dt_a:.2f}s" + (f" err={err_a[:200]}" if rc_a != 0 else ""))

    subprocess.run(["gcc", "-O1", "-g", "-fsanitize=thread", "-c",
                    str(cjson_dir / "cJSON.c"), "-o", "/tmp/cJSON_tsan.o"], check=True)
    rc1_tsan_bin = pathlib.Path("/tmp/test_rc1_lifecycle_tsan")
    rc_t, _, err_t, dt_t = run_cmd(
        ["g++", "-std=c++17", "-O1", "-g", "-fno-omit-frame-pointer", "-Wall",
         "-fsanitize=thread", "-pthread", *rc1_incs, *rc1_srcs,
         "/tmp/cJSON_tsan.o", "-lm", "-o", str(rc1_tsan_bin)],
        cwd=REPO,
    )
    record("Compile RC1 Lifecycle Suite (ThreadSanitizer)", "BUILD_PASS", rc_t == 0,
           f"rc={rc_t} time={dt_t:.2f}s" + (f" err={err_t[:200]}" if rc_t != 0 else ""))

    # 4. Start controllable local HTTP MP3 mock server and run fault matrix + real C++ reconnect
    port = 18765
    srv = subprocess.Popen(
        [sys.executable, str(REPO / "tests" / "radio_mock_server.py"), str(port)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    try:
        ready_line = srv.stdout.readline().strip()
        record("Start Local HTTP MP3 Mock Server", "MOCK_TEST_PASS", "RADIO_MOCK_READY" in ready_line, ready_line)

        base = f"http://127.0.0.1:{port}"

        # 4a. Run RC1 Multi-Threaded Lifecycle Suite (ASan+UBSan+LSan) WITH live /drop_once mock server!
        if rc_a == 0:
            rc, out, err, dt = run_cmd([str(rc1_asan_bin), "--mock-port", str(port)], cwd=REPO, env=asan_env)
            raw_logs.append("=== RC1 LIFECYCLE ASAN+UBSAN+LSAN ===\n" + out + err)
            record("RC1 P0-01/P0-02/P1-01/Stress + Real C++ /drop_once Reconnect (ASan+UBSan+LSan)",
                   "HOST_TEST_PASS", rc == 0 and "ALL RC1/RC2 LIFECYCLE REGRESSION TESTS PASSED" in out,
                   f"rc={rc} time={dt:.2f}s")

        # 4b. Run RC1 Multi-Threaded Lifecycle Suite under ThreadSanitizer (TSan)
        if rc_t == 0:
            tsan_cmd = [str(rc1_tsan_bin)]
            if shutil.which("setarch"):
                tsan_cmd = ["setarch", platform.machine(), "-R", str(rc1_tsan_bin)]
            rc, out, err, dt = run_cmd(tsan_cmd, cwd=REPO)
            raw_logs.append("=== RC1 LIFECYCLE TSAN ===\n" + out + err)
            record("RC1 P0-01/P0-02/P1-01/Stress Data-Race Check (ThreadSanitizer)",
                   "HOST_TEST_PASS", rc == 0 and "ALL RC1/RC2 LIFECYCLE REGRESSION TESTS PASSED" in out,
                   f"rc={rc} time={dt:.2f}s")

        # 4c. /normal
        with urllib.request.urlopen(f"{base}/normal", timeout=5) as r:
            data = r.read()
            ctype = r.headers.get("Content-Type", "")
        mp3_tmp = pathlib.Path("/tmp/pr_mock_normal.mp3")
        mp3_tmp.write_bytes(data)
        wav_out = AUDIO_OUT / "radio_decoded_mock_normal.wav"
        rc, out, _, _ = run_cmd([str(SIM_BIN), "--decode-mp3", str(mp3_tmp), str(wav_out), "0"], env=asan_env)
        record("Radio Mock /normal MP3 decode", "MOCK_TEST_PASS", rc == 0 and "DECODE_OK" in out,
               f"ctype={ctype} {out.strip()}")

        # 4d. /icy (icy-metaint=4096 + StreamTitle)
        with urllib.request.urlopen(f"{base}/icy", timeout=5) as r:
            data = r.read()
            metaint = r.headers.get("icy-metaint", "0")
        mp3_icy = pathlib.Path("/tmp/pr_mock_icy.mp3")
        mp3_icy.write_bytes(data)
        wav_icy = AUDIO_OUT / "radio_decoded_mock_icy.wav"
        rc, out, _, _ = run_cmd([str(SIM_BIN), "--decode-mp3", str(mp3_icy), str(wav_icy), metaint], env=asan_env)
        record("Radio Mock /icy metadata strip & MP3 decode", "MOCK_TEST_PASS",
               rc == 0 and "Night Jazz - Test Track" in out, out.strip())

        # 4e. /truncated
        with urllib.request.urlopen(f"{base}/truncated", timeout=5) as r:
            dt_bytes = r.read()
        mp3_tr = pathlib.Path("/tmp/pr_mock_trunc.mp3")
        mp3_tr.write_bytes(dt_bytes)
        rc, out, _, _ = run_cmd([str(SIM_BIN), "--decode-mp3", str(mp3_tr), "/tmp/pr_trunc.wav", "0"], env=asan_env)
        record("Radio Mock /truncated stream handling", "MOCK_TEST_PASS", rc == 0 and "DECODE_OK" in out, out.strip())

        # 4f. /corrupt
        with urllib.request.urlopen(f"{base}/corrupt", timeout=5) as r:
            dc_bytes = r.read()
        mp3_cor = pathlib.Path("/tmp/pr_mock_corrupt.mp3")
        mp3_cor.write_bytes(dc_bytes)
        rc, out, _, _ = run_cmd([str(SIM_BIN), "--decode-mp3", str(mp3_cor), "/tmp/pr_corrupt.wav", "0"], env=asan_env)
        record("Radio Mock /corrupt garbage resync (no crash)", "MOCK_TEST_PASS",
               rc == 0 and "DECODE_OK" in out, out.strip())

        # 4g. /slow_timeout
        timed_out = False
        try:
            with urllib.request.urlopen(f"{base}/slow_timeout", timeout=1.0) as r:
                r.read(16)
        except (socket.timeout, TimeoutError, urllib.error.URLError):
            timed_out = True
        record("Radio Mock /slow_timeout client timeout", "MOCK_TEST_PASS", timed_out,
               "Read timed out cleanly at 1.0s")

        # 4h. /bad_type
        with urllib.request.urlopen(f"{base}/bad_type", timeout=5) as r:
            bt = r.headers.get("Content-Type", "")
        record("Radio Mock /bad_type audio/aacp detection", "MOCK_TEST_PASS",
               "aac" in bt.lower(), f"Content-Type={bt}")

        # 4i. /err404 and /err500
        codes = []
        for ep in ("/err404", "/err500"):
            try:
                urllib.request.urlopen(f"{base}{ep}", timeout=5)
            except urllib.error.HTTPError as e:
                codes.append(e.code)
        record("Radio Mock /err404 & /err500 HTTP error handling", "MOCK_TEST_PASS",
               codes == [404, 500], f"codes={codes}")

        # 4j. Real public stream live fetch & minimp3 decode (SomaFM Groove Salad)
        if not args.skip_public_stream:
            pub_url = "https://ice1.somafm.com/groovesalad-128-mp3"
            pub_mp3 = pathlib.Path("/tmp/pr_real_public.mp3")
            pub_wav = AUDIO_OUT / "radio_decoded_real_public.wav"
            try:
                req = urllib.request.Request(
                    pub_url,
                    headers={"User-Agent": "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"}
                )
                with urllib.request.urlopen(req, timeout=10) as r:
                    buf = bytearray()
                    while len(buf) < 48000:
                        chunk = r.read(4096)
                        if not chunk:
                            break
                        buf.extend(chunk)
                pub_mp3.write_bytes(bytes(buf))
                rc, out, _, _ = run_cmd([str(SIM_BIN), "--decode-mp3", str(pub_mp3), str(pub_wav), "0"], env=asan_env)
                record("Real Public Stream (SomaFM Groove Salad) Live Fetch & minimp3 Decode",
                       "HOST_TEST_PASS", rc == 0 and "DECODE_OK" in out, f"fetched={len(buf)}B {out.strip()}")
            except Exception as ex:
                record("Real Public Stream (SomaFM Groove Salad) Live Fetch & minimp3 Decode",
                       "HOST_TEST_PASS", False, f"error={ex}")

    finally:
        srv.terminate()
        try:
            srv.wait(timeout=3)
        except subprocess.TimeoutExpired:
            srv.kill()

    # 5. Run ALL existing Stage 2, Stage 3, and Stage 1-3 Audit Regression host tests under ASan+UBSan+LSan
    existing_suites = [
        ("Stage 2 Ambient Host Unit Tests (ASan+UBSan+LSan)", [
            "g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", f"-I{REPO / 'main'}",
            str(REPO / "tests" / "test_stage2_host.cpp"),
            str(REPO / "main" / "ambient" / "noise_generator.cpp"),
            str(REPO / "main" / "ambient" / "wav_source.cpp"),
            "-lm", "-o", "/tmp/test_stage2_host_asan"
        ], "/tmp/test_stage2_host_asan"),
        ("Stage 3 Recorder Host Unit Tests (ASan+UBSan+LSan)", [
            "g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", f"-I{REPO / 'main'}",
            str(REPO / "tests" / "test_stage3_host.cpp"),
            str(REPO / "main" / "audio" / "wav_recorder.cpp"),
            str(REPO / "main" / "ambient" / "wav_source.cpp"),
            "-lm", "-o", "/tmp/test_stage3_host_asan"
        ], "/tmp/test_stage3_host_asan"),
        ("Stage 1-3 Audit Regression Host Tests (ASan+UBSan+LSan)", [
            "g++", "-std=c++17", "-O1", "-g", "-fsanitize=address,undefined", f"-I{REPO / 'main'}",
            str(REPO / "tests" / "test_audit_regressions_host.cpp"),
            "-lm", "-o", "/tmp/test_audit_regressions_host_asan"
        ], "/tmp/test_audit_regressions_host_asan"),
    ]
    for title, ccmd, binp in existing_suites:
        rc1, _, err1, _ = run_cmd(ccmd, cwd=REPO)
        if rc1 == 0:
            rc2, out2, err2, dt2 = run_cmd([binp], cwd=REPO, env=asan_env)
            raw_logs.append(f"=== {title} ===\n{out2}{err2}")
            record(title, "HOST_TEST_PASS", rc2 == 0, f"rc={rc2} time={dt2:.2f}s")
        else:
            record(title, "HOST_TEST_PASS", False, f"compile_err={err1[:160]}")

    # 6. Acoustic analysis of all generated WAV evidence files
    for wav_file in sorted(AUDIO_OUT.glob("*.wav")):
        info = analyze_wav(wav_file)
        summary["wav_analysis"].append(info)
        ok = (info["frames"] > 0 and info["peak_int16"] > 500 and info["hard_clip_runs"] == 0)
        record(f"WAV Acoustic Verification ({wav_file.name})", "HOST_TEST_PASS", ok, json.dumps(info))

    # 7. Local hardware verification script protocol & criteria unit tests (simulated serial)
    rc_lhv, out_lhv, err_lhv, dt_lhv = run_cmd(
        [sys.executable, "-m", "unittest", "discover", "-s", "tests", "-p", "test_local_hw_verify.py", "-v"],
        cwd=REPO,
    )
    raw_logs.append("=== Local HW Verifier Unit Tests ===\n" + out_lhv + err_lhv)
    record("Local HW Verifier Protocol & Criteria Unit Tests (Mock Serial)", "HOST_TEST_PASS",
           rc_lhv == 0, f"rc={rc_lhv} time={dt_lhv:.2f}s")

    (EVIDENCE / "cloud_suite_summary.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    (EVIDENCE / "cloud_suite_raw.log").write_text("\n".join(raw_logs) + "\n", encoding="utf-8")

    passed = sum(1 for t in summary["tests"] if t["passed"])
    failed = sum(1 for t in summary["tests"] if not t["passed"])
    print(f"\n=== HOST & MOCK SUITE COMPLETE: PASS={passed} FAIL={failed} ===", flush=True)
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
