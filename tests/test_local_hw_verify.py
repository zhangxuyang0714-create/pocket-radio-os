#!/usr/bin/env python3
"""
Unit tests for tools/local_hw_verify.py using a simulated serial transport.
Covers:
  1. Full happy path (offline + live radio) with realistic async state transitions
  2. Explicit rejection of ok=0 on pr_rec_start, pr_synth_play, pr_radio_play
  3. Timeout / unresponsive serial console
  4. Wrong firmware version and missing required fields (fw_ver, heap_largest, heap_min)
  5. Low heap_free / low heap_largest rejection
  6. State inconsistency:
     - Ambient active id != requested id
     - Recorder pr_rec_ls only contains pre-existing file (no new file created)
     - Synth gain not applied
     - Live radio err != '-' or kbps == 0
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import local_hw_verify as lhv  # noqa: E402


class FakeClock:
    def __init__(self) -> None:
        self.t = 0.0

    def now(self) -> float:
        return self.t

    def sleep(self, dt: float) -> None:
        self.t += dt


class MockSerialTransport:
    """Deterministic scripted serial responder."""

    def __init__(self, handler):
        self._handler = handler
        self.commands: list[str] = []

    def read_initial(self) -> str:
        return ""

    def send_and_read(self, cmd: str, read_window_s: float = 0.8) -> str:
        self.commands.append(cmd)
        return self._handler(cmd, len(self.commands))

    def close(self) -> None:
        pass


def make_happy_responder(overrides: dict | None = None):
    overrides = overrides or {}
    state = {
        "audio_state": 0,
        "amb_id": 0,
        "amb_req": 0,
        "rec_state": 0,
        "rec_polls": 0,
        "rec_stop_polls": 0,
        "rec_files": [("REC_000001.wav", 64044, 2000)],
        "rec_last": "-",
        "synth_state": 0,
        "synth_preset": 0,
        "synth_g": [65, 25, 20],
        "radio_state": 0,
        "radio_id": 0,
        "radio_polls": 0,
    }

    def handle(cmd: str, _seq: int) -> str:
        if cmd in overrides:
            v = overrides[cmd]
            return v(state) if callable(v) else v

        if cmd == "pr_status":
            return (
                "@STATUS display=240x135 rot=1 usb=1 bat_valid=1 bat_mv=4120 bat_pct=92 "
                "bat_chg=1 wifi=3 sd=1 heap_free=88400 heap_largest=42000 heap_min=61200 "
                "fw_ver=0.6.0-rc2 app_sha=0123456789abcdef\n"
            )
        if cmd == "pr_sd_info":
            return "@SD_INFO status=1 detected=1 sdhc=1 cid=SD16G phys_bytes=15931539456 fs_type=3 total=15000000000 used=100000000 free=14900000000\n"
        if cmd.startswith("pr_audio_play "):
            aid = int(cmd.split()[1])
            state["audio_state"] = 2  # Buffering first, then Playing
            state["amb_id"] = aid
            state["amb_req"] = aid
            return f"@AUDIO_PLAY id={aid}\n"
        if cmd == "pr_audio_status":
            if state["audio_state"] == 2:
                state["audio_state"] = 3
            return (
                f"@AUDIO_STATUS state={state['audio_state']} id={state['amb_id']} "
                f"req_id={state['amb_req']} rate=16000 vol=20 underrun=0 elapsed_ms=420 "
                "stack_hwm=2048 heap_free=84000 heap_largest=40000\n"
            )
        if cmd == "pr_audio_stop":
            state["audio_state"] = 0
            state["amb_id"] = 0
            return "@AUDIO_STOP\n"
        if cmd == "pr_rec_ls":
            lines = [f"@REC_LS {n} {sz} {dur}" for n, sz, dur in state["rec_files"]]
            lines.append(f"@REC_LS_END count={len(state['rec_files'])}")
            return "\n".join(lines) + "\n"
        if cmd == "pr_rec_start":
            state["rec_state"] = 5
            state["rec_polls"] = 0
            return "@REC_START ok=1\n"
        if cmd == "pr_rec_stop":
            state["rec_state"] = 6  # Saving first, then Idle
            state["rec_stop_polls"] = 0
            return "@REC_STOP\n"
        if cmd == "pr_rec_status":
            if state["rec_state"] == 5:
                state["rec_polls"] += 1
                nbytes = 32000 * state["rec_polls"]
                return (
                    f"@REC_STATUS state=5 src=2 paused=0 file=REC_000002.tmp last={state['rec_last']} "
                    f"elapsed_ms=1200 bytes={nbytes} peak=4096 ovf=0 free_mb=14000 heap_free=80000 heap_largest=36000\n"
                )
            if state["rec_state"] == 6:
                state["rec_stop_polls"] += 1
                if state["rec_stop_polls"] >= 2:
                    state["rec_state"] = 0
                    state["rec_last"] = "REC_000002.wav"
                    if not any(n == "REC_000002.wav" for n, _, _ in state["rec_files"]):
                        state["rec_files"].append(("REC_000002.wav", 64044, 2000))
                return (
                    f"@REC_STATUS state={state['rec_state']} src=0 paused=0 file=- last={state['rec_last']} "
                    "elapsed_ms=0 bytes=64000 peak=0 ovf=0 free_mb=14000 heap_free=81000 heap_largest=36000\n"
                )
            return (
                f"@REC_STATUS state=0 src=0 paused=0 file=- last={state['rec_last']} "
                "elapsed_ms=0 bytes=0 peak=0 ovf=0 free_mb=14000 heap_free=82000 heap_largest=38000\n"
            )
        if cmd == "pr_radio_ls":
            return (
                "@RADIO_LS 8 1 88.5 SakuraJazz http://example.invalid/stream.mp3\n"
                "@RADIO_LS 12 1 92.1 SomaFM https://example.invalid/soma.mp3\n"
                "@RADIO_LS_END count=2\n"
            )
        if cmd.startswith("pr_radio_play "):
            rid = int(cmd.split()[1])
            state["radio_state"] = 1  # Connecting -> Buffering -> Playing
            state["radio_id"] = rid
            state["radio_polls"] = 0
            return f"@RADIO_PLAY id={rid} ok=1\n"
        if cmd == "pr_radio_status":
            if state["radio_state"] in (1, 2):
                state["radio_polls"] += 1
                state["radio_state"] = 2 if state["radio_polls"] == 1 else 3
            return (
                f"@RADIO_STATUS state={state['radio_state']} id={state['radio_id']} req={state['radio_id']} "
                "rate=44100 kbps=128 buf=65 reconn=0 title=JazzNight err=- heap_free=68000 heap_largest=28000\n"
            )
        if cmd == "pr_radio_stop":
            state["radio_state"] = 0
            state["radio_id"] = 0
            return "@RADIO_STOP\n"
        if cmd == "pr_synth_ls":
            return (
                "@SYNTH_LS 1 RainCafe 65 25 20\n"
                "@SYNTH_LS 2 DeepFocus 50 40 30\n"
                "@SYNTH_LS_END count=2\n"
            )
        if cmd.startswith("pr_synth_play "):
            pid = int(cmd.split()[1])
            state["synth_state"] = 3
            state["synth_preset"] = pid
            return f"@SYNTH_PLAY id={pid} ok=1\n"
        if cmd.startswith("pr_synth_gain "):
            _, tr, pct = cmd.split()
            state["synth_g"][int(tr)] = int(pct)
            return f"@SYNTH_GAIN track={tr} pct={pct}\n"
        if cmd == "pr_synth_status":
            g0, g1, g2 = state["synth_g"]
            return (
                f"@SYNTH_STATUS state={state['synth_state']} preset={state['synth_preset']} "
                f"g0={g0} g1={g1} g2={g2} rate=16000 elapsed_ms=900 heap_free=83000 heap_largest=39000\n"
            )
        if cmd == "pr_synth_stop":
            state["synth_state"] = 0
            state["synth_preset"] = 0
            return "@SYNTH_STOP\n"
        return ""

    return handle


class LocalHwVerifyTests(unittest.TestCase):
    def _cfg(self, with_radio_live: bool = True) -> lhv.VerifyConfig:
        return lhv.VerifyConfig(
            expected_version="0.6.0-rc2",
            with_radio_live=with_radio_live,
            poll_interval_s=0.1,
            state_timeout_s=1.0,
            radio_timeout_s=2.0,
            record_hold_s=0.0,
        )

    def test_happy_path_full_including_live_radio(self) -> None:
        clk = FakeClock()
        tr = MockSerialTransport(make_happy_responder())
        rep = lhv.run_verification(tr, self._cfg(True), sleep_fn=clk.sleep, clock_fn=clk.now)
        self.assertEqual(rep.overall, "PASS", msg=rep.steps)
        self.assertEqual(rep.counts["fail"], 0)
        self.assertNotIn("help", tr.commands)
        self.assertIn("pr_audio_play 1", tr.commands)
        self.assertIn("pr_rec_ls", tr.commands)
        self.assertIn("pr_radio_ls", tr.commands)
        self.assertIn("pr_synth_ls", tr.commands)
        self.assertIn("pr_synth_play 1", tr.commands)

    def test_rejects_ok_zero_on_rec_synth_radio(self) -> None:
        clk = FakeClock()
        tr = MockSerialTransport(make_happy_responder({
            "pr_rec_start": "@REC_START ok=0\n",
            "pr_synth_play 1": "@SYNTH_PLAY id=1 ok=0\n",
            "pr_radio_play 8": "@RADIO_PLAY id=8 ok=0\n",
        }))
        rep = lhv.run_verification(tr, self._cfg(True), sleep_fn=clk.sleep, clock_fn=clk.now)
        self.assertEqual(rep.overall, "FAIL")
        by_step = {s["step"]: s["verdict"] for s in rep.steps}
        self.assertEqual(by_step["stage3_rec_start"], "FAIL")
        self.assertEqual(by_step["stage5_synth_play_ack"], "FAIL")
        self.assertEqual(by_step["stage4_radio_live_play_ack"], "FAIL")

    def test_timeout_unresponsive_serial_fails(self) -> None:
        clk = FakeClock()
        tr = MockSerialTransport(lambda _cmd, _seq: "")
        rep = lhv.run_verification(tr, self._cfg(False), sleep_fn=clk.sleep, clock_fn=clk.now)
        self.assertEqual(rep.overall, "FAIL")
        self.assertGreater(rep.counts["fail"], 0)

    def test_wrong_firmware_version_and_missing_fields_fail(self) -> None:
        v, reason, _ = lhv.validate_status(
            "@STATUS display=240x135 rot=1 usb=1 bat_valid=1 bat_mv=4100 bat_pct=90 "
            "bat_chg=1 wifi=3 sd=1 heap_free=80000 heap_largest=40000 heap_min=60000 "
            "fw_ver=0.5.0-old app_sha=0123456789abcdef\n",
            expected_version="0.6.0-rc2",
            expected_app_sha=None,
            min_heap_bytes=20000,
            min_largest_block=12000,
        )
        self.assertEqual(v, "FAIL")
        self.assertIn("version mismatch", reason)

        # Missing heap_min -> MUST FAIL (never silent pass)
        v2, reason2, _ = lhv.validate_status(
            "@STATUS display=240x135 rot=1 usb=1 bat_valid=1 bat_mv=4100 bat_pct=90 "
            "bat_chg=1 wifi=3 sd=1 heap_free=80000 heap_largest=40000 "
            "fw_ver=0.6.0-rc2 app_sha=0123456789abcdef\n",
            expected_version="0.6.0-rc2",
            expected_app_sha=None,
            min_heap_bytes=20000,
            min_largest_block=12000,
        )
        self.assertEqual(v2, "FAIL")
        self.assertIn("heap_min", reason2)

    def test_low_heap_fails(self) -> None:
        v, reason, _ = lhv.validate_status(
            "@STATUS display=240x135 rot=1 usb=1 bat_valid=1 bat_mv=4100 bat_pct=90 "
            "bat_chg=1 wifi=3 sd=1 heap_free=15000 heap_largest=14000 heap_min=12000 "
            "fw_ver=0.6.0-rc2 app_sha=0123456789abcdef\n",
            expected_version="0.6.0-rc2",
            expected_app_sha=None,
            min_heap_bytes=20000,
            min_largest_block=12000,
        )
        self.assertEqual(v, "FAIL")
        self.assertIn("heap_free", reason)

        v2, reason2, _ = lhv.validate_status(
            "@STATUS display=240x135 rot=1 usb=1 bat_valid=1 bat_mv=4100 bat_pct=90 "
            "bat_chg=1 wifi=3 sd=1 heap_free=50000 heap_largest=8000 heap_min=12000 "
            "fw_ver=0.6.0-rc2 app_sha=0123456789abcdef\n",
            expected_version="0.6.0-rc2",
            expected_app_sha=None,
            min_heap_bytes=20000,
            min_largest_block=12000,
        )
        self.assertEqual(v2, "FAIL")
        self.assertIn("heap_largest", reason2)

    def test_ambient_id_mismatch_fails(self) -> None:
        clk = FakeClock()
        tr = MockSerialTransport(make_happy_responder({
            "pr_audio_status": (
                "@AUDIO_STATUS state=3 id=2 req_id=1 rate=16000 vol=20 underrun=0 "
                "elapsed_ms=200 stack_hwm=2048 heap_free=80000 heap_largest=38000\n"
            ),
        }))
        rep = lhv.run_verification(tr, self._cfg(False), sleep_fn=clk.sleep, clock_fn=clk.now)
        by_step = {s["step"]: s for s in rep.steps}
        self.assertEqual(by_step["stage2_ambient_verify_playing"]["verdict"], "FAIL")
        self.assertIn("mismatch", by_step["stage2_ambient_verify_playing"]["reason"].lower())

    def test_preexisting_recording_not_counted_as_new_recording(self) -> None:
        clk = FakeClock()
        # pr_rec_ls ALWAYS returns only pre-existing REC_000001.wav
        tr = MockSerialTransport(make_happy_responder({
            "pr_rec_ls": "@REC_LS REC_000001.wav 64044 2000\n@REC_LS_END count=1\n",
        }))
        rep = lhv.run_verification(tr, self._cfg(False), sleep_fn=clk.sleep, clock_fn=clk.now)
        by_step = {s["step"]: s for s in rep.steps}
        self.assertEqual(by_step["stage3_rec_verify_new_file"]["verdict"], "FAIL")
        self.assertIn("No new recording file created", by_step["stage3_rec_verify_new_file"]["reason"])

    def test_synth_gain_not_applied_and_radio_error_fail(self) -> None:
        clk = FakeClock()
        tr = MockSerialTransport(make_happy_responder({
            "pr_synth_status": (
                "@SYNTH_STATUS state=3 preset=1 g0=65 g1=25 g2=20 rate=16000 "
                "elapsed_ms=500 heap_free=80000 heap_largest=36000\n"
            ),
            "pr_radio_status": (
                "@RADIO_STATUS state=8 id=0 req=8 rate=0 kbps=0 buf=0 reconn=3 "
                "title=- err=connection_failed heap_free=70000 heap_largest=30000\n"
            ),
        }))
        rep = lhv.run_verification(tr, self._cfg(True), sleep_fn=clk.sleep, clock_fn=clk.now)
        by_step = {s["step"]: s["verdict"] for s in rep.steps}
        self.assertEqual(by_step["stage5_synth_gain"], "FAIL")
        self.assertEqual(by_step["stage4_radio_live_verify_playing"], "FAIL")


if __name__ == "__main__":
    unittest.main()
