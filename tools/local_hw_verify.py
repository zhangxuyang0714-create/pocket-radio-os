#!/usr/bin/env python3
"""
Pocket Radio OS — Local Hardware Automated Verification Script (RC2)
Runs on the user's Linux PC connected to M5Stack Cardputer-ADV over USB-Serial/JTAG.

Protocol strictly matches `handle_serial_cmd()` in `main/app_main.cpp`.
Does NOT equate serial ACK with hardware functionality PASS: every async operation
is verified by deadline-based status polling against AudioState enums, active IDs,
new recording file creation, heap thresholds, and firmware version identity.

Dependencies: pyserial (`pip install pyserial`) — only required for live serial I/O;
unit tests can import and exercise all parsing/verification logic with a mock transport.
"""

from __future__ import annotations

import argparse
import glob
import json
import re
import sys
import time
from dataclasses import dataclass, field
from datetime import datetime
from enum import IntEnum
from pathlib import Path
from typing import Callable, Protocol


class AudioState(IntEnum):
    IDLE = 0
    CONNECTING = 1
    BUFFERING = 2
    PLAYING = 3
    PAUSED = 4
    RECORDING = 5
    SAVING = 6
    STOPPING = 7
    ERROR = 8


class SerialTransport(Protocol):
    def send_and_read(self, cmd: str, read_window_s: float = 0.8) -> str: ...
    def read_initial(self) -> str: ...
    def close(self) -> None: ...


class PySerialTransport:
    def __init__(self, port: str, baud: int = 115200):
        try:
            import serial  # type: ignore
        except ImportError as exc:
            raise RuntimeError("pyserial is not installed. Run: pip install pyserial") from exc
        self._ser = serial.Serial(port, baud, timeout=0.1)
        time.sleep(0.4)

    def read_initial(self) -> str:
        waiting = self._ser.in_waiting or 0
        if waiting <= 0:
            return ""
        return self._ser.read(waiting).decode("utf-8", errors="replace")

    def send_and_read(self, cmd: str, read_window_s: float = 0.8) -> str:
        self._ser.reset_input_buffer()
        self._ser.write((cmd.strip() + "\r\n").encode("utf-8"))
        self._ser.flush()
        deadline = time.monotonic() + read_window_s
        chunks: list[str] = []
        while time.monotonic() < deadline:
            data = self._ser.read(self._ser.in_waiting or 1)
            if data:
                chunks.append(data.decode("utf-8", errors="replace"))
            else:
                time.sleep(0.03)
        return "".join(chunks)

    def close(self) -> None:
        self._ser.close()


PANIC_RE = re.compile(r"Guru Meditation|Backtrace|abort\(\) was called|CORRUPT HEAP", re.IGNORECASE)
APP_SHA_RE = re.compile(r"^[0-9a-fA-F]{16}$")


def has_panic(text: str) -> bool:
    return bool(PANIC_RE.search(text))


def find_prefixed_lines(raw: str, prefix: str) -> list[str]:
    out: list[str] = []
    for line in raw.splitlines():
        s = line.strip()
        if s == prefix or s.startswith(prefix + " "):
            out.append(s)
    return out


def parse_kv_line(raw: str, prefix: str) -> dict[str, str] | None:
    lines = find_prefixed_lines(raw, prefix)
    if not lines:
        return None
    line = lines[-1]
    rest = line[len(prefix):].strip()
    kv: dict[str, str] = {}
    for tok in rest.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            kv[k] = v
    return kv


def require_int_fields(kv: dict[str, str], keys: tuple[str, ...]) -> tuple[dict[str, int] | None, str | None]:
    parsed: dict[str, int] = {}
    for k in keys:
        if k not in kv:
            return None, f"Missing required field '{k}'"
        try:
            parsed[k] = int(kv[k])
        except ValueError:
            return None, f"Non-integer value for '{k}': {kv[k]!r}"
    return parsed, None


def parse_rec_ls(raw: str) -> tuple[dict[str, tuple[int, int]] | None, int | None, str | None]:
    end_kv = parse_kv_line(raw, "@REC_LS_END")
    if end_kv is None:
        return None, None, "Missing @REC_LS_END terminator"
    end_ints, err = require_int_fields(end_kv, ("count",))
    if err or end_ints is None:
        return None, None, f"Invalid @REC_LS_END: {err}"
    files: dict[str, tuple[int, int]] = {}
    for line in find_prefixed_lines(raw, "@REC_LS"):
        parts = line.split()
        if len(parts) < 4:
            return None, None, f"Malformed @REC_LS line: {line}"
        fname = parts[1]
        try:
            sz = int(parts[2])
            dur = int(parts[3])
        except ValueError:
            return None, None, f"Invalid numeric fields in @REC_LS line: {line}"
        files[fname] = (sz, dur)
    if len(files) != end_ints["count"]:
        return None, None, f"@REC_LS item count ({len(files)}) != @REC_LS_END count ({end_ints['count']})"
    return files, end_ints["count"], None


def parse_radio_ls(raw: str) -> tuple[dict[int, dict], int | None, str | None]:
    end_kv = parse_kv_line(raw, "@RADIO_LS_END")
    if end_kv is None:
        return {}, None, "Missing @RADIO_LS_END terminator"
    end_ints, err = require_int_fields(end_kv, ("count",))
    if err or end_ints is None:
        return {}, None, f"Invalid @RADIO_LS_END: {err}"
    stations: dict[int, dict] = {}
    for line in find_prefixed_lines(raw, "@RADIO_LS"):
        parts = line.split(maxsplit=5)
        if len(parts) < 6:
            return {}, None, f"Malformed @RADIO_LS line: {line}"
        try:
            sid = int(parts[1])
            enabled = int(parts[2])
        except ValueError:
            return {}, None, f"Invalid ID/enabled in @RADIO_LS line: {line}"
        stations[sid] = {"enabled": enabled, "freq": parts[3], "name": parts[4], "url": parts[5]}
    if len(stations) != end_ints["count"]:
        return {}, None, f"@RADIO_LS item count ({len(stations)}) != @RADIO_LS_END count ({end_ints['count']})"
    return stations, end_ints["count"], None


def parse_synth_ls(raw: str) -> tuple[dict[int, dict], int | None, str | None]:
    end_kv = parse_kv_line(raw, "@SYNTH_LS_END")
    if end_kv is None:
        return {}, None, "Missing @SYNTH_LS_END terminator"
    end_ints, err = require_int_fields(end_kv, ("count",))
    if err or end_ints is None:
        return {}, None, f"Invalid @SYNTH_LS_END: {err}"
    presets: dict[int, dict] = {}
    for line in find_prefixed_lines(raw, "@SYNTH_LS"):
        parts = line.split()
        if len(parts) < 6:
            return {}, None, f"Malformed @SYNTH_LS line: {line}"
        try:
            pid = int(parts[1])
            g0, g1, g2 = int(parts[-3]), int(parts[-2]), int(parts[-1])
        except ValueError:
            return {}, None, f"Invalid numeric fields in @SYNTH_LS line: {line}"
        name = " ".join(parts[2:-3])
        presets[pid] = {"name": name, "gains": (g0, g1, g2)}
    if len(presets) != end_ints["count"]:
        return {}, None, f"@SYNTH_LS item count ({len(presets)}) != @SYNTH_LS_END count ({end_ints['count']})"
    return presets, end_ints["count"], None


def validate_status(
    raw: str,
    expected_version: str | None,
    expected_app_sha: str | None,
    min_heap_bytes: int,
    min_largest_block: int,
) -> tuple[str, str, dict | None]:
    if not raw.strip():
        return "FAIL", "No serial response received (timeout)", None
    if has_panic(raw):
        return "FAIL", "Firmware panic/backtrace detected in serial output", None
    kv = parse_kv_line(raw, "@STATUS")
    if kv is None:
        return "FAIL", "Missing @STATUS response line", None

    req_ints = ("rot", "usb", "bat_valid", "bat_mv", "bat_pct", "bat_chg",
                "wifi", "sd", "heap_free", "heap_largest", "heap_min")
    ints, err = require_int_fields(kv, req_ints)
    if err or ints is None:
        return "FAIL", f"Incomplete @STATUS: {err}", None

    for req_str in ("display", "fw_ver", "app_sha"):
        if req_str not in kv or not kv[req_str] or kv[req_str] == "-":
            return "FAIL", f"Missing or empty required field '{req_str}' in @STATUS", None

    if expected_version and kv["fw_ver"] != expected_version:
        return "FAIL", f"Firmware version mismatch: got {kv['fw_ver']!r}, expected {expected_version!r}", None
    if not APP_SHA_RE.match(kv["app_sha"]):
        return "FAIL", f"Invalid app_sha format in @STATUS: {kv['app_sha']!r}", None
    if expected_app_sha and kv["app_sha"].lower() != expected_app_sha.lower():
        return "FAIL", f"app_sha mismatch: got {kv['app_sha']!r}, expected {expected_app_sha!r}", None

    if ints["heap_free"] < min_heap_bytes:
        return "FAIL", f"heap_free={ints['heap_free']} B < threshold {min_heap_bytes} B", None
    if ints["heap_largest"] < min_largest_block:
        return "FAIL", f"heap_largest={ints['heap_largest']} B < threshold {min_largest_block} B", None
    if ints["heap_min"] <= 0:
        return "FAIL", f"Invalid heap_min={ints['heap_min']} B", None

    detail = (
        f"fw_ver={kv['fw_ver']} app_sha={kv['app_sha']} display={kv['display']} "
        f"heap_free={ints['heap_free']} heap_largest={ints['heap_largest']} heap_min={ints['heap_min']}"
    )
    return "PASS", detail, {**kv, **ints}


@dataclass
class VerifyConfig:
    expected_version: str | None = "0.6.0-rc2"
    expected_app_sha: str | None = None
    min_heap_bytes: int = 20000
    min_largest_block: int = 12000
    with_radio_live: bool = False
    radio_id: int = 8
    ambient_id: int = 1
    synth_preset_id: int = 1
    synth_gain_track: int = 0
    synth_gain_pct: int = 80
    poll_interval_s: float = 0.25
    cmd_window_s: float = 0.6
    state_timeout_s: float = 5.0
    radio_timeout_s: float = 12.0
    record_hold_s: float = 2.0


@dataclass
class VerifyReport:
    overall: str
    counts: dict[str, int]
    steps: list[dict] = field(default_factory=list)
    initial_buffer: str = ""


def poll_until(
    transport: SerialTransport,
    cmd: str,
    prefix: str,
    predicate: Callable[[dict[str, str]], tuple[bool, str | None]],
    timeout_s: float,
    poll_interval_s: float,
    cmd_window_s: float,
    sleep_fn: Callable[[float], None] = time.sleep,
    clock_fn: Callable[[], float] = time.monotonic,
) -> tuple[bool, dict[str, str] | None, str, str]:
    """Poll a status command until predicate returns (True, msg), hard-fails, or deadline expires."""
    deadline = clock_fn() + timeout_s
    last_raw = ""
    last_kv: dict[str, str] | None = None
    last_reason = f"Timed out after {timeout_s:.1f}s waiting for {prefix}"
    while True:
        raw = transport.send_and_read(cmd, cmd_window_s)
        last_raw = raw
        if has_panic(raw):
            return False, None, "Firmware panic/backtrace detected while polling", raw
        kv = parse_kv_line(raw, prefix)
        if kv is not None:
            last_kv = kv
            done, err_or_ok = predicate(kv)
            if done:
                if err_or_ok and err_or_ok.startswith("HARD_FAIL:"):
                    return False, kv, err_or_ok[len("HARD_FAIL:"):].strip(), raw
                return True, kv, err_or_ok or "Condition met", raw
            if err_or_ok:
                last_reason = err_or_ok
        elif not raw.strip():
            last_reason = f"No response to {cmd}"
        else:
            last_reason = f"Missing {prefix} line in response"

        if clock_fn() >= deadline:
            return False, last_kv, last_reason, last_raw
        sleep_fn(poll_interval_s)


def run_verification(
    transport: SerialTransport,
    cfg: VerifyConfig,
    sleep_fn: Callable[[float], None] = time.sleep,
    clock_fn: Callable[[], float] = time.monotonic,
) -> VerifyReport:
    initial_buf = transport.read_initial()
    steps: list[dict] = []

    def add(step: str, cmd: str, verdict: str, reason: str, output: str) -> None:
        steps.append({
            "step": step,
            "cmd": cmd,
            "verdict": verdict,
            "reason": reason,
            "output": output.strip(),
        })

    # 1. Stage 1: pr_status (firmware version, heap_free, heap_largest, heap_min)
    raw = transport.send_and_read("pr_status", cfg.cmd_window_s)
    v, reason, _ = validate_status(
        raw, cfg.expected_version, cfg.expected_app_sha,
        cfg.min_heap_bytes, cfg.min_largest_block,
    )
    add("stage1_status_version_heap", "pr_status", v, reason, raw)

    # 2. Stage 1: pr_sd_info
    raw = transport.send_and_read("pr_sd_info", cfg.cmd_window_s)
    sd_mounted = False
    if not raw.strip():
        add("stage1_sd_info", "pr_sd_info", "FAIL", "No serial response received (timeout)", raw)
    elif has_panic(raw):
        add("stage1_sd_info", "pr_sd_info", "FAIL", "Firmware panic detected", raw)
    else:
        kv = parse_kv_line(raw, "@SD_INFO")
        if kv is None:
            add("stage1_sd_info", "pr_sd_info", "FAIL", "Missing @SD_INFO line", raw)
        else:
            ints, err = require_int_fields(kv, ("status", "detected", "free", "total"))
            if err or ints is None:
                add("stage1_sd_info", "pr_sd_info", "FAIL", f"Incomplete @SD_INFO: {err}", raw)
            elif ints["status"] != 1 or ints["detected"] != 1:
                add("stage1_sd_info", "pr_sd_info", "FAIL",
                    f"SD card not mounted (status={ints['status']}, detected={ints['detected']})", raw)
            else:
                sd_mounted = True
                add("stage1_sd_info", "pr_sd_info", "PASS",
                    f"SD mounted (free={ints['free']} B, total={ints['total']} B)", raw)

    # 3. Stage 2: Ambient playback (pr_audio_play <id> + polled AudioState::Playing & active id == requested id)
    amb_cmd = f"pr_audio_play {cfg.ambient_id}"
    raw = transport.send_and_read(amb_cmd, cfg.cmd_window_s)
    kv = parse_kv_line(raw, "@AUDIO_PLAY")
    if has_panic(raw):
        add("stage2_ambient_play_ack", amb_cmd, "FAIL", "Firmware panic detected", raw)
        amb_ack_ok = False
    elif "@AUDIO_ERR" in raw:
        add("stage2_ambient_play_ack", amb_cmd, "FAIL", f"Firmware returned error: {raw.strip()}", raw)
        amb_ack_ok = False
    elif kv is None or kv.get("id") != str(cfg.ambient_id):
        add("stage2_ambient_play_ack", amb_cmd, "FAIL",
            f"Expected @AUDIO_PLAY id={cfg.ambient_id}, got {raw.strip()!r}", raw)
        amb_ack_ok = False
    else:
        add("stage2_ambient_play_ack", amb_cmd, "PASS", f"Command accepted (id={cfg.ambient_id})", raw)
        amb_ack_ok = True

    if amb_ack_ok:
        def _amb_playing(k: dict[str, str]) -> tuple[bool, str | None]:
            ints, err = require_int_fields(k, ("state", "id", "req_id", "rate"))
            if err or ints is None:
                return False, f"Incomplete @AUDIO_STATUS: {err}"
            st = ints["state"]
            if st == AudioState.ERROR:
                return True, f"HARD_FAIL: AudioEngine entered Error state (id={ints['id']}, req_id={ints['req_id']})"
            if st == AudioState.PLAYING:
                if ints["id"] != cfg.ambient_id or ints["req_id"] != cfg.ambient_id:
                    return True, (
                        f"HARD_FAIL: Ambient ID mismatch while Playing: "
                        f"active id={ints['id']}, req_id={ints['req_id']}, expected={cfg.ambient_id}"
                    )
                if ints["rate"] <= 0:
                    return True, f"HARD_FAIL: Invalid sample rate={ints['rate']}"
                return True, f"Playing confirmed (state=Playing, id={ints['id']}, rate={ints['rate']})"
            return False, f"Waiting for Playing (current state={st}, id={ints['id']})"

        ok, _, reason, last_raw = poll_until(
            transport, "pr_audio_status", "@AUDIO_STATUS", _amb_playing,
            cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
        )
        add("stage2_ambient_verify_playing", "pr_audio_status", "PASS" if ok else "FAIL", reason, last_raw)

        stop_raw = transport.send_and_read("pr_audio_stop", cfg.cmd_window_s)
        if not find_prefixed_lines(stop_raw, "@AUDIO_STOP"):
            add("stage2_ambient_stop", "pr_audio_stop", "FAIL", "Missing @AUDIO_STOP ack", stop_raw)
        else:
            ok_idle, _, reason_idle, idle_raw = poll_until(
                transport, "pr_audio_status", "@AUDIO_STATUS",
                lambda k: (
                    k.get("state") == str(int(AudioState.IDLE)),
                    "AudioEngine returned to Idle" if k.get("state") == str(int(AudioState.IDLE))
                    else f"Waiting for Idle (state={k.get('state')})",
                ),
                cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
            )
            add("stage2_ambient_stop", "pr_audio_stop -> pr_audio_status",
                "PASS" if ok_idle else "FAIL", reason_idle, idle_raw)
    else:
        add("stage2_ambient_verify_playing", "pr_audio_status", "FAIL", "Skipped due to play ACK failure", "")

    # 4. Stage 3: Recorder (pr_rec_ls before -> pr_rec_start ok=1 -> poll Recording -> pr_rec_stop -> poll Idle -> pr_rec_ls new file!)
    raw_before = transport.send_and_read("pr_rec_ls", cfg.cmd_window_s)
    before_files, before_cnt, err_before = parse_rec_ls(raw_before)
    if has_panic(raw_before) or err_before is not None or before_files is None:
        add("stage3_rec_ls_before", "pr_rec_ls", "FAIL", err_before or "Panic detected", raw_before)
        before_files = {}
    else:
        add("stage3_rec_ls_before", "pr_rec_ls", "PASS", f"Baseline recordings count={before_cnt}", raw_before)

    raw_start = transport.send_and_read("pr_rec_start", cfg.cmd_window_s)
    kv_start = parse_kv_line(raw_start, "@REC_START")
    rec_started = False
    if has_panic(raw_start):
        add("stage3_rec_start", "pr_rec_start", "FAIL", "Firmware panic detected", raw_start)
    elif kv_start is None or "ok" not in kv_start:
        add("stage3_rec_start", "pr_rec_start", "FAIL", "Missing @REC_START ok=<0|1>", raw_start)
    elif kv_start["ok"] != "1":
        add("stage3_rec_start", "pr_rec_start", "FAIL", f"Recorder rejected start: ok={kv_start['ok']}", raw_start)
    else:
        add("stage3_rec_start", "pr_rec_start", "PASS", "Recorder accepted start (ok=1)", raw_start)
        rec_started = True

    if rec_started:
        def _rec_active(k: dict[str, str]) -> tuple[bool, str | None]:
            ints, err = require_int_fields(k, ("state", "bytes", "ovf"))
            if err or ints is None:
                return False, f"Incomplete @REC_STATUS: {err}"
            if ints["state"] == AudioState.ERROR:
                return True, "HARD_FAIL: Recorder entered Error state"
            if ints["state"] == AudioState.RECORDING and ints["bytes"] > 0:
                return True, f"Recording active (state=Recording, bytes={ints['bytes']}, file={k.get('file')})"
            return False, f"Waiting for Recording with bytes>0 (state={ints['state']}, bytes={ints['bytes']})"

        ok_rec, _, reason_rec, raw_rec_st = poll_until(
            transport, "pr_rec_status", "@REC_STATUS", _rec_active,
            cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
        )
        add("stage3_rec_verify_recording", "pr_rec_status", "PASS" if ok_rec else "FAIL", reason_rec, raw_rec_st)

        if ok_rec and cfg.record_hold_s > 0:
            sleep_fn(cfg.record_hold_s)

        raw_stop = transport.send_and_read("pr_rec_stop", cfg.cmd_window_s)
        if not find_prefixed_lines(raw_stop, "@REC_STOP"):
            add("stage3_rec_stop", "pr_rec_stop", "FAIL", "Missing @REC_STOP ack", raw_stop)
        else:
            def _rec_saved(k: dict[str, str]) -> tuple[bool, str | None]:
                ints, err = require_int_fields(k, ("state",))
                if err or ints is None:
                    return False, f"Incomplete @REC_STATUS: {err}"
                if ints["state"] == AudioState.ERROR:
                    return True, "HARD_FAIL: Recorder entered Error state while saving"
                if ints["state"] == AudioState.IDLE:
                    last_f = k.get("last", "-")
                    if not last_f or last_f == "-":
                        return True, "HARD_FAIL: Recorder returned to Idle without last_saved_filename"
                    return True, f"Recording finalized cleanly (state=Idle, last={last_f})"
                return False, f"Waiting for save completion (state={ints['state']})"

            ok_save, save_kv, reason_save, raw_save = poll_until(
                transport, "pr_rec_status", "@REC_STATUS", _rec_saved,
                cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
            )
            add("stage3_rec_stop_and_save", "pr_rec_stop -> pr_rec_status",
                "PASS" if ok_save else "FAIL", reason_save, raw_save)

            raw_after = transport.send_and_read("pr_rec_ls", cfg.cmd_window_s)
            after_files, after_cnt, err_after = parse_rec_ls(raw_after)
            if has_panic(raw_after) or err_after is not None or after_files is None:
                add("stage3_rec_verify_new_file", "pr_rec_ls", "FAIL", err_after or "Panic detected", raw_after)
            else:
                new_names = sorted(set(after_files.keys()) - set(before_files.keys()))
                if not new_names:
                    add("stage3_rec_verify_new_file", "pr_rec_ls", "FAIL",
                        f"No new recording file created (before={len(before_files)}, after={after_cnt}); "
                        "pre-existing recordings are NOT accepted as evidence", raw_after)
                else:
                    newest = new_names[-1]
                    sz, dur = after_files[newest]
                    if sz <= 44 or dur <= 0:
                        add("stage3_rec_verify_new_file", "pr_rec_ls", "FAIL",
                            f"New recording {newest} invalid (size_bytes={sz}, duration_ms={dur})", raw_after)
                    elif save_kv and save_kv.get("last") not in (None, "-") and save_kv["last"] not in new_names:
                        add("stage3_rec_verify_new_file", "pr_rec_ls", "FAIL",
                            f"last_saved_filename={save_kv['last']} not found among new files {new_names}", raw_after)
                    else:
                        add("stage3_rec_verify_new_file", "pr_rec_ls", "PASS",
                            f"New recording verified: {newest} ({sz} B, {dur} ms)", raw_after)

    # 5. Stage 4: Radio station list (pr_radio_ls)
    raw_rls = transport.send_and_read("pr_radio_ls", cfg.cmd_window_s)
    stations, scnt, err_rls = parse_radio_ls(raw_rls)
    if has_panic(raw_rls) or err_rls is not None:
        add("stage4_radio_ls", "pr_radio_ls", "FAIL", err_rls or "Panic detected", raw_rls)
    elif not scnt or scnt <= 0:
        add("stage4_radio_ls", "pr_radio_ls", "FAIL", "No radio stations returned by pr_radio_ls", raw_rls)
    elif cfg.radio_id not in stations:
        add("stage4_radio_ls", "pr_radio_ls", "FAIL",
            f"Target station ID {cfg.radio_id} not present in pr_radio_ls ({sorted(stations.keys())})", raw_rls)
    else:
        add("stage4_radio_ls", "pr_radio_ls", "PASS",
            f"Loaded {scnt} stations (target ID {cfg.radio_id} present)", raw_rls)

    # 6. Stage 5: Synthesizer (pr_synth_ls -> pr_synth_play ok=1 -> poll Playing & preset -> pr_synth_gain -> poll gain -> stop)
    raw_sls = transport.send_and_read("pr_synth_ls", cfg.cmd_window_s)
    presets, pcnt, err_sls = parse_synth_ls(raw_sls)
    if has_panic(raw_sls) or err_sls is not None:
        add("stage5_synth_ls", "pr_synth_ls", "FAIL", err_sls or "Panic detected", raw_sls)
    elif not pcnt or cfg.synth_preset_id not in presets:
        add("stage5_synth_ls", "pr_synth_ls", "FAIL",
            f"Target synth preset ID {cfg.synth_preset_id} not found (count={pcnt})", raw_sls)
    else:
        add("stage5_synth_ls", "pr_synth_ls", "PASS", f"Loaded {pcnt} synth presets", raw_sls)

    synth_play_cmd = f"pr_synth_play {cfg.synth_preset_id}"
    raw_sp = transport.send_and_read(synth_play_cmd, cfg.cmd_window_s)
    kv_sp = parse_kv_line(raw_sp, "@SYNTH_PLAY")
    synth_ok = False
    if has_panic(raw_sp):
        add("stage5_synth_play_ack", synth_play_cmd, "FAIL", "Firmware panic detected", raw_sp)
    elif kv_sp is None or "ok" not in kv_sp:
        add("stage5_synth_play_ack", synth_play_cmd, "FAIL", "Missing @SYNTH_PLAY id=... ok=<0|1>", raw_sp)
    elif kv_sp["ok"] != "1" or kv_sp.get("id") != str(cfg.synth_preset_id):
        add("stage5_synth_play_ack", synth_play_cmd, "FAIL",
            f"Synth play rejected or ID mismatch: {kv_sp}", raw_sp)
    else:
        add("stage5_synth_play_ack", synth_play_cmd, "PASS", f"Synth play accepted (id={cfg.synth_preset_id}, ok=1)", raw_sp)
        synth_ok = True

    if synth_ok:
        def _synth_playing(k: dict[str, str]) -> tuple[bool, str | None]:
            ints, err = require_int_fields(k, ("state", "preset", "g0", "g1", "g2", "rate"))
            if err or ints is None:
                return False, f"Incomplete @SYNTH_STATUS: {err}"
            if ints["state"] == AudioState.ERROR:
                return True, "HARD_FAIL: Synth entered Error state"
            if ints["state"] == AudioState.PLAYING:
                if ints["preset"] != cfg.synth_preset_id:
                    return True, f"HARD_FAIL: Active synth preset={ints['preset']} != requested {cfg.synth_preset_id}"
                return True, f"Synth playing confirmed (preset={ints['preset']}, rate={ints['rate']})"
            return False, f"Waiting for Synth Playing (state={ints['state']}, preset={ints['preset']})"

        ok_sp, _, reason_sp, raw_sst = poll_until(
            transport, "pr_synth_status", "@SYNTH_STATUS", _synth_playing,
            cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
        )
        add("stage5_synth_verify_playing", "pr_synth_status", "PASS" if ok_sp else "FAIL", reason_sp, raw_sst)

        gain_cmd = f"pr_synth_gain {cfg.synth_gain_track} {cfg.synth_gain_pct}"
        raw_g = transport.send_and_read(gain_cmd, cfg.cmd_window_s)
        kv_g = parse_kv_line(raw_g, "@SYNTH_GAIN")
        if kv_g is None or kv_g.get("track") != str(cfg.synth_gain_track) or kv_g.get("pct") != str(cfg.synth_gain_pct):
            add("stage5_synth_gain", gain_cmd, "FAIL", f"Expected @SYNTH_GAIN ack, got {raw_g.strip()!r}", raw_g)
        else:
            gain_key = f"g{cfg.synth_gain_track}"
            def _gain_applied(k: dict[str, str]) -> tuple[bool, str | None]:
                ints, err = require_int_fields(k, ("state", "preset", gain_key))
                if err or ints is None:
                    return False, f"Incomplete @SYNTH_STATUS: {err}"
                if ints[gain_key] == cfg.synth_gain_pct and ints["preset"] == cfg.synth_preset_id:
                    return True, f"Verified {gain_key}={ints[gain_key]} on preset={ints['preset']}"
                return False, f"Waiting for {gain_key}={cfg.synth_gain_pct} (got {ints[gain_key]})"

            ok_g, _, reason_g, raw_gst = poll_until(
                transport, "pr_synth_status", "@SYNTH_STATUS", _gain_applied,
                cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
            )
            add("stage5_synth_gain", f"{gain_cmd} -> pr_synth_status",
                "PASS" if ok_g else "FAIL", reason_g, raw_gst)

        raw_sstop = transport.send_and_read("pr_synth_stop", cfg.cmd_window_s)
        if not find_prefixed_lines(raw_sstop, "@SYNTH_STOP"):
            add("stage5_synth_stop", "pr_synth_stop", "FAIL", "Missing @SYNTH_STOP ack", raw_sstop)
        else:
            ok_sidle, _, reason_sidle, raw_sidle = poll_until(
                transport, "pr_synth_status", "@SYNTH_STATUS",
                lambda k: (
                    k.get("state") == str(int(AudioState.IDLE)),
                    "Synth stopped cleanly (state=Idle)" if k.get("state") == str(int(AudioState.IDLE))
                    else f"Waiting for Idle (state={k.get('state')})",
                ),
                cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
            )
            add("stage5_synth_stop", "pr_synth_stop -> pr_synth_status",
                "PASS" if ok_sidle else "FAIL", reason_sidle, raw_sidle)

    # 7. Stage 4 Live Network Radio (optional --with-radio-live)
    if cfg.with_radio_live:
        rplay_cmd = f"pr_radio_play {cfg.radio_id}"
        raw_rp = transport.send_and_read(rplay_cmd, cfg.cmd_window_s)
        kv_rp = parse_kv_line(raw_rp, "@RADIO_PLAY")
        if has_panic(raw_rp):
            add("stage4_radio_live_play_ack", rplay_cmd, "FAIL", "Firmware panic detected", raw_rp)
        elif kv_rp is None or kv_rp.get("ok") != "1" or kv_rp.get("id") != str(cfg.radio_id):
            add("stage4_radio_live_play_ack", rplay_cmd, "FAIL",
                f"Radio play rejected or invalid ack: {kv_rp or raw_rp.strip()!r}", raw_rp)
        else:
            add("stage4_radio_live_play_ack", rplay_cmd, "PASS", f"Radio play accepted (id={cfg.radio_id}, ok=1)", raw_rp)

            def _radio_playing(k: dict[str, str]) -> tuple[bool, str | None]:
                ints, err = require_int_fields(k, ("state", "id", "req", "rate", "kbps", "buf"))
                if err or ints is None:
                    return False, f"Incomplete @RADIO_STATUS: {err}"
                err_key = k.get("err", "")
                if not err_key:
                    return False, "Missing 'err' field in @RADIO_STATUS"
                if err_key != "-":
                    return True, f"HARD_FAIL: Radio reported error err={err_key!r} (state={ints['state']})"
                if ints["state"] == AudioState.ERROR:
                    return True, f"HARD_FAIL: Radio entered Error state (err={err_key!r})"
                if ints["state"] == AudioState.PLAYING:
                    if ints["id"] != cfg.radio_id:
                        return True, f"HARD_FAIL: Active radio id={ints['id']} != requested {cfg.radio_id}"
                    if ints["rate"] <= 0 or ints["kbps"] <= 0:
                        return True, f"HARD_FAIL: Invalid stream metrics rate={ints['rate']} kbps={ints['kbps']}"
                    return True, (
                        f"Radio Playing confirmed (id={ints['id']}, rate={ints['rate']} Hz, "
                        f"kbps={ints['kbps']}, buf={ints['buf']}%, err=-)"
                    )
                return False, f"Waiting for Radio Playing (state={ints['state']}, buf={ints['buf']}%)"

            ok_rl, _, reason_rl, raw_rl = poll_until(
                transport, "pr_radio_status", "@RADIO_STATUS", _radio_playing,
                cfg.radio_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
            )
            add("stage4_radio_live_verify_playing", "pr_radio_status",
                "PASS" if ok_rl else "FAIL", reason_rl, raw_rl)

            raw_rstop = transport.send_and_read("pr_radio_stop", cfg.cmd_window_s)
            if not find_prefixed_lines(raw_rstop, "@RADIO_STOP"):
                add("stage4_radio_live_stop", "pr_radio_stop", "FAIL", "Missing @RADIO_STOP ack", raw_rstop)
            else:
                ok_ridle, _, reason_ridle, raw_ridle = poll_until(
                    transport, "pr_radio_status", "@RADIO_STATUS",
                    lambda k: (
                        k.get("state") == str(int(AudioState.IDLE)),
                        "Radio stopped cleanly (state=Idle)" if k.get("state") == str(int(AudioState.IDLE))
                        else f"Waiting for Idle (state={k.get('state')})",
                    ),
                    cfg.state_timeout_s, cfg.poll_interval_s, cfg.cmd_window_s, sleep_fn, clock_fn,
                )
                add("stage4_radio_live_stop", "pr_radio_stop -> pr_radio_status",
                    "PASS" if ok_ridle else "FAIL", reason_ridle, raw_ridle)
    else:
        add("stage4_radio_live_stream", f"pr_radio_play {cfg.radio_id}", "SKIP",
            "Pass --with-radio-live after Wi-Fi is configured to verify live streaming", "")

    # 8. Stage 6: Post-test heap & health check
    raw_post = transport.send_and_read("pr_status", cfg.cmd_window_s)
    v_post, reason_post, _ = validate_status(
        raw_post, cfg.expected_version, cfg.expected_app_sha,
        cfg.min_heap_bytes, cfg.min_largest_block,
    )
    add("stage6_post_test_status", "pr_status", v_post, reason_post, raw_post)

    n_pass = sum(1 for s in steps if s["verdict"] == "PASS")
    n_fail = sum(1 for s in steps if s["verdict"] == "FAIL")
    n_skip = sum(1 for s in steps if s["verdict"] == "SKIP")
    overall = "PASS" if n_fail == 0 else "FAIL"
    return VerifyReport(
        overall=overall,
        counts={"pass": n_pass, "fail": n_fail, "skip": n_skip},
        steps=steps,
        initial_buffer=initial_buf,
    )


def resolve_port(cli_port: str | None) -> str:
    if cli_port:
        if not Path(cli_port).exists():
            print(f"[ERROR] Serial port does not exist: {cli_port}", file=sys.stderr)
            sys.exit(2)
        return cli_port

    found: list[str] = []
    for pattern in ("/dev/ttyACM*", "/dev/ttyUSB*"):
        found.extend(sorted(glob.glob(pattern)))

    if not found:
        print("[ERROR] No /dev/ttyACM* or /dev/ttyUSB* found. Pass --port <dev>.", file=sys.stderr)
        sys.exit(2)
    if len(found) > 1:
        print("[ERROR] Multiple serial ports detected; refusing to guess:", file=sys.stderr)
        for p in found:
            print(f"  - {p}", file=sys.stderr)
        print("Re-run with explicit --port <dev>.", file=sys.stderr)
        sys.exit(2)
    return found[0]


def main() -> int:
    parser = argparse.ArgumentParser(description="Pocket Radio OS Local Hardware Verifier (RC2)")
    parser.add_argument("--port", default=None, help="Serial port (required if >1 serial device)")
    parser.add_argument("--baud", type=int, default=115200, help="Console baud rate (default 115200)")
    parser.add_argument("--expected-version", default="0.6.0-rc2",
                        help="Expected fw_ver in @STATUS (default: 0.6.0-rc2; pass '' to skip exact match)")
    parser.add_argument("--expected-app-sha", default=None,
                        help="Optional expected 16-hex app_sha prefix in @STATUS")
    parser.add_argument("--with-radio-live", action="store_true",
                        help="Test live Wi-Fi radio streaming (requires Wi-Fi already configured)")
    parser.add_argument("--radio-id", type=int, default=8,
                        help="Station ID for --with-radio-live (default 8 = HTTP Sakura Jazz)")
    parser.add_argument("--min-heap-bytes", type=int, default=20000,
                        help="Minimum acceptable heap_free bytes (default 20000)")
    parser.add_argument("--min-largest-block", type=int, default=12000,
                        help="Minimum acceptable heap_largest bytes (default 12000)")
    parser.add_argument("--out-dir", default="hw_verify_out",
                        help="Output directory for hardware acceptance report")
    args = parser.parse_args()

    port = resolve_port(args.port)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    ts = datetime.now().strftime("%Y%m%d_%H%M%S")

    print(f"[INFO] Opening {port} @ {args.baud} baud...")
    try:
        transport = PySerialTransport(port, args.baud)
    except Exception as exc:
        print(f"[ERROR] Failed to open serial port {port}: {exc}", file=sys.stderr)
        return 2

    cfg = VerifyConfig(
        expected_version=args.expected_version or None,
        expected_app_sha=args.expected_app_sha,
        min_heap_bytes=args.min_heap_bytes,
        min_largest_block=args.min_largest_block,
        with_radio_live=args.with_radio_live,
        radio_id=args.radio_id,
    )
    try:
        report = run_verification(transport, cfg)
    finally:
        transport.close()

    for s in report.steps:
        print(f"[{s['verdict']}] {s['step']} (`{s['cmd']}`): {s['reason']}")

    json_path = out_dir / f"hw_verify_{ts}.json"
    md_path = out_dir / f"hw_verify_{ts}_report.md"

    json_path.write_text(json.dumps({
        "timestamp": ts,
        "port": port,
        "baud": args.baud,
        "overall": report.overall,
        "counts": report.counts,
        "initial_buffer": report.initial_buffer,
        "steps": report.steps,
    }, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    lines = [
        f"# Pocket Radio OS Local Hardware Verification Report ({ts})",
        "",
        f"- **Overall Verdict**: `{report.overall}` (`PASS={report.counts['pass']}`, `FAIL={report.counts['fail']}`, `SKIP={report.counts['skip']}`)",
        f"- **Port**: `{port}` @ `{args.baud}` baud",
        f"- **Expected Firmware**: `fw_ver={cfg.expected_version or '(any)'}` `app_sha={cfg.expected_app_sha or '(format-checked)'}`",
        f"- **Live Radio Tested**: `{cfg.with_radio_live}` (station ID `{cfg.radio_id}`)",
        "- **Note**: Serial state verification confirms firmware state transitions and telemetry; human auditory check of speaker/microphone and visual LCD inspection remain mandatory for full hardware sign-off.",
        "",
        "## Summary Table",
        "",
        "| Step | Command | Verdict | Reason |",
        "|---|---|---|---|",
    ]
    for s in report.steps:
        lines.append(f"| `{s['step']}` | `{s['cmd']}` | **{s['verdict']}** | {s['reason']} |")

    if report.counts["fail"] > 0:
        lines.extend(["", "## Failed Checks (Action Required)", ""])
        for s in report.steps:
            if s["verdict"] == "FAIL":
                lines.append(f"- **`{s['step']}` (`{s['cmd']}`)**: {s['reason']}")

    lines.extend(["", "## Raw Serial Outputs", ""])
    for s in report.steps:
        lines.append(f"### {s['step']} (`{s['cmd']}`) — `{s['verdict']}`")
        lines.append("```text")
        lines.append(s["output"] or "(no output)")
        lines.append("```")
        lines.append("")

    md_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"\n[SUMMARY] Overall={report.overall} PASS={report.counts['pass']} FAIL={report.counts['fail']} SKIP={report.counts['skip']}")
    print(f"[REPORT]  {md_path}")
    print(f"[JSON]    {json_path}")
    return 0 if report.counts["fail"] == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
