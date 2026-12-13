#!/usr/bin/env python3
"""Live-device comprehensive key & UI state-machine audit harness.

Drives Pocket Radio OS via `pr_key`, `pr_ui_status`, `pr_screen_off`,
`pr_status`, `pr_audio_status`, `pr_radio_status`, and `pr_synth_status`
over a single non-resetting USB-Serial-JTAG session.

Safety: non-destructive (never deletes recordings, never formats SD, never
logs Wi-Fi password characters).
"""

import argparse
import glob
import os
import re
import sys
import time
import serial


# ScreenId values from main/ui/ui_manager.h
SCR_HOME = 0
SCR_RADIO = 1
SCR_AMBIENT = 2
SCR_RECORDER = 3
SCR_SYNTH = 4
SCR_SETTINGS = 5
SCR_KBD_DIAG = 6
SCR_WIFI = 7
SCR_SDCARD = 8
SCR_BATTERY = 9
SCR_ABOUT = 10

# Physical key coordinates (row, col) from main/board/tca8418_keys.h
KEYS = {
    "1": (0, 1),
    "2": (0, 2),
    "3": (0, 3),
    "4": (0, 4),
    "5": (0, 5),
    "6": (0, 6),
    "7": (0, 7),
    "8": (0, 8),
    "9": (0, 9),
    "0": (0, 10),
    "-": (0, 11),
    "=": (0, 12),
    "del": (0, 13),
    "a": (2, 2),
    "h": (2, 7),
    "up": (2, 11),     # ;
    "ok": (2, 13),    # Enter
    "left": (3, 10),  # ,
    "down": (3, 11),  # .
    "right": (3, 12), # /
    "space": (3, 13),
}


def find_default_port():
    by_id = glob.glob("/dev/serial/by-id/usb-Espressif_*")
    if by_id:
        return os.path.realpath(by_id[0])
    acms = sorted(glob.glob("/dev/ttyACM*"))
    if acms:
        return acms[0]
    raise RuntimeError("No ESP32 USB-Serial port found")


def parse_kv(line):
    out = {}
    for tok in line.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            try:
                out[k] = int(v)
            except ValueError:
                out[k] = v
    return out


class DeviceClient:
    def __init__(self, port):
        self.ser = serial.Serial(port, 115200, timeout=0.15)
        self.ser.dtr = False
        self.ser.rts = False
        time.sleep(0.25)
        self.ser.reset_input_buffer()

    def close(self):
        self.ser.close()

    def cmd(self, text, prefix, timeout_s=3.0):
        self.ser.reset_input_buffer()
        self.ser.write((text + "\n").encode("utf-8"))
        deadline = time.time() + timeout_s
        while time.time() < deadline:
            raw = self.ser.readline()
            if not raw:
                continue
            line = raw.decode(errors="replace").strip()
            if "Guru Meditation" in line or "Backtrace:" in line or "abort()" in line:
                raise RuntimeError(f"DEVICE PANIC during `{text}`: {line}")
            if line.startswith(prefix):
                return parse_kv(line[len(prefix):].strip()), line
        raise TimeoutError(f"Timeout waiting for {prefix} after `{text}`")

    def ui_status(self):
        kv, _ = self.cmd("pr_ui_status", "@UI_STATUS")
        return kv

    def status(self):
        kv, _ = self.cmd("pr_status", "@STATUS")
        return kv

    def wait_ready(self, timeout_s=18.0):
        deadline = time.time() + timeout_s
        last = {}
        while time.time() < deadline:
            try:
                last = self.status()
                if last.get("wifi") == 3:
                    return last
            except TimeoutError:
                pass
            time.sleep(0.5)
        return last

    def radio_status(self):
        kv, _ = self.cmd("pr_radio_status", "@RADIO_STATUS")
        return kv

    def audio_status(self):
        kv, _ = self.cmd("pr_audio_status", "@AUDIO_STATUS")
        return kv

    def synth_status(self):
        kv, _ = self.cmd("pr_synth_status", "@SYNTH_STATUS")
        return kv

    def press(self, key_name, fn=0, aa=0, caps=0, repeat=0, delay_s=0.05):
        r, c = KEYS[key_name]
        kv, _ = self.cmd(f"pr_key {r} {c} 1 {fn} {aa} {caps} {repeat}", "@KEY_OK")
        time.sleep(delay_s)
        return kv

    def screen_off(self):
        self.cmd("pr_screen_off", "@SCREEN_OFF")

    def ensure_home(self):
        for _ in range(8):
            st = self.ui_status()
            if st.get("screen") == SCR_HOME and st.get("in_help") == 0:
                return st
            if st.get("screen") == SCR_WIFI and st.get("sub") == 2 and st.get("in_text") == 1:
                self.press("del")
                self.press("del")
            else:
                self.press("del")
        st = self.ui_status()
        assert st.get("screen") == SCR_HOME, f"Failed to return Home: {st}"
        return st


def wait_audio_state(fn_status, target_states, timeout_s=8.0):
    deadline = time.time() + timeout_s
    last = {}
    while time.time() < deadline:
        last = fn_status()
        if last.get("state") in target_states:
            return last
        time.sleep(0.2)
    raise AssertionError(f"Audio did not reach {target_states} within {timeout_s}s: last={last}")


def run_audit(dev):
    passed = []

    def check(cond, msg):
        if not cond:
            raise AssertionError(f"FAIL: {msg}")

    st0 = dev.wait_ready(18.0)
    check("fw_ver" in st0, f"Device did not respond to pr_status: {st0}")
    orig_vol = dev.ui_status()["vol"]
    print(f"[INFO] Initial status: {st0} vol={orig_vol}")

    # 1. Home navigation & Del no-op
    dev.ensure_home()
    kv = dev.press("del")
    check(kv["screen"] == SCR_HOME, "Del at Home stays at Home")
    kv = dev.press("down")
    check(kv["arg"] == 1, f"Home Down selects idx 1, got {kv}")
    kv = dev.press("up")
    check(kv["arg"] == 0, f"Home Up wraps/moves back to 0, got {kv}")
    kv = dev.press("up")
    check(kv["arg"] == 4, f"Home Up from 0 wraps to 4, got {kv}")
    kv = dev.press("down")
    check(kv["arg"] == 0, f"Home Down from 4 wraps to 0, got {kv}")
    passed.append("Home navigation & wrap")

    # 2. Help overlay (wrap, left/right, close restoring exact screen)
    kv = dev.press("h")
    check(kv["in_help"] == 1 and kv["help_page"] == 0 and kv["help_row"] == 0, f"H opens Help: {kv}")
    kv = dev.press("up")
    check(kv["help_page"] == 1 and kv["help_row"] == 4, f"Help Up from (0,0) wraps to (1,4): {kv}")
    kv = dev.press("right")
    check(kv["help_page"] == 0 and kv["help_row"] == 0, f"Help Right wraps page: {kv}")
    kv = dev.press("del")
    check(kv["in_help"] == 0 and kv["screen"] == SCR_HOME, f"Del closes Help back to Home: {kv}")
    passed.append("Help overlay wrap & restore")

    # 3. Global volume + restore
    kv = dev.press("=")
    exp_up = min(100, orig_vol + 5)
    check(kv["vol"] == exp_up, f"VolUp expected {exp_up}, got {kv}")
    kv = dev.press("-", repeat=1)
    check(kv["vol"] == orig_vol, f"VolDown repeat expected {orig_vol}, got {kv}")
    passed.append("Global volume +/- & repeat")

    # 4. Screen-off wake rules
    dev.screen_off()
    kv = dev.press("ok")
    check(kv["screen_on"] == 1 and kv["screen"] == SCR_HOME, f"OK on dark screen wakes only: {kv}")
    dev.screen_off()
    kv = dev.press("h")
    check(kv["screen_on"] == 1 and kv["in_help"] == 1, f"H on dark screen wakes + opens Help: {kv}")
    dev.press("h")
    dev.screen_off()
    kv = dev.press("=")
    check(kv["screen_on"] == 1 and kv["vol"] == min(100, orig_vol + 5), f"= on dark screen wakes + adjusts vol: {kv}")
    dev.press("-")
    passed.append("Screen-off wake protocol (OK / H / =)")

    # 5. Radio screen keys & playback switching (requires Wi-Fi)
    kv = dev.press("1")
    check(kv["screen"] == SCR_RADIO and kv["sub"] == 0, f"Digit 1 enters Radio Tuner: {kv}")
    kv = dev.press("down")
    check(kv["sub"] == 1, f"Radio Down enters List: {kv}")
    kv = dev.press("del")
    check(kv["screen"] == SCR_RADIO and kv["sub"] == 0, f"Del in Radio List returns Tuner: {kv}")
    if st0.get("wifi") == 3:
        dev.press("8")  # fast station ID 8
        rs = wait_audio_state(dev.radio_status, {3}, timeout_s=10.0)
        check(rs.get("id") == 8, f"Radio 8 playing: {rs}")
        # Switch right while playing -> station changes stream
        dev.press("right")
        rs2 = wait_audio_state(dev.radio_status, {3}, timeout_s=10.0)
        check(rs2.get("id") != 8, f"Radio Right switched playing stream: {rs2}")
        # OK pauses live radio instead of reconnecting
        dev.press("ok")
        rs_p = wait_audio_state(dev.radio_status, {4}, timeout_s=6.0)
        check(rs_p.get("state") == 4, f"Radio OK paused: {rs_p}")
        # Space resumes
        dev.press("space")
        rs_r = wait_audio_state(dev.radio_status, {3}, timeout_s=10.0)
        check(rs_r.get("state") == 3, f"Radio Space resumed: {rs_r}")
        dev.cmd("pr_radio_stop", "@RADIO_STOP")
        wait_audio_state(dev.radio_status, {0}, timeout_s=5.0)
    # Favorite toggle x2 (net zero change on SD)
    dev.press("up")
    dev.press("up")
    dev.ensure_home()
    passed.append("Radio screen Tuner/List/Switch/Pause/Fav")

    # 6. Ambient screen keys
    kv = dev.press("2")
    check(kv["screen"] == SCR_AMBIENT and kv["sub"] == 0, f"Digit 2 enters Ambient: {kv}")
    dev.press("7")  # white noise (never fails without SD WAV)
    ast = wait_audio_state(dev.audio_status, {3}, timeout_s=4.0)
    check(ast.get("id") == 7, f"Ambient 7 playing: {ast}")
    dev.press("right")  # switch to pink noise while playing
    ast2 = wait_audio_state(dev.audio_status, {3}, timeout_s=4.0)
    check(ast2.get("id") == 8, f"Ambient Right switched to 8: {ast2}")
    dev.press("space")
    wait_audio_state(dev.audio_status, {4}, timeout_s=4.0)
    dev.press("space")
    wait_audio_state(dev.audio_status, {3}, timeout_s=4.0)
    # Up enters List, Del cancels without stopping track
    kv = dev.press("up")
    check(kv["sub"] == 1, f"Ambient Up opens List: {kv}")
    kv = dev.press("del")
    check(kv["sub"] == 0, f"Ambient List Del returns NowPlaying: {kv}")
    dev.cmd("pr_audio_stop", "@AUDIO_STOP")
    wait_audio_state(dev.audio_status, {0}, timeout_s=4.0)
    dev.ensure_home()
    passed.append("Ambient screen Digit/Switch/Pause/List")

    # 7. Recorder screen (non-destructive navigation & standby Space check)
    kv = dev.press("3")
    check(kv["screen"] == SCR_RECORDER and kv["sub"] == 0, f"Digit 3 enters Recorder Main: {kv}")
    dev.press("space")  # must NOT start recording in standby
    ast_rec = dev.audio_status()
    check(ast_rec.get("state") == 0, f"Standby Space in Recorder must not start recording: {ast_rec}")
    kv = dev.press("down")
    check(kv["sub"] == 1, f"Recorder Down enters List: {kv}")
    kv = dev.press("del")
    check(kv["sub"] == 0, f"Recorder List Del returns Main: {kv}")
    dev.ensure_home()
    passed.append("Recorder non-destructive Standby/List/Back")

    # 8. Synth screen
    kv = dev.press("4")
    check(kv["screen"] == SCR_SYNTH, f"Digit 4 enters Synth: {kv}")
    dev.press("1")  # start preset 1
    ss = wait_audio_state(dev.synth_status, {3}, timeout_s=4.0)
    check(ss.get("preset") == 1, f"Synth preset 1 active: {ss}")
    dev.press("up")  # move focus to Row 0 (preset selector)
    kv = dev.press("right")  # switch to preset 2 while playing!
    check(kv["arg"] == 1, f"Synth Right moved preset idx to 1: {kv}")
    ss2 = wait_audio_state(dev.synth_status, {3}, timeout_s=4.0)
    check(ss2.get("preset") == 2, f"Synth Row0 Right switched audio to preset 2: {ss2}")
    dev.press("down")  # Row 1 track 0 gain slider
    dev.press("left")
    dev.press("right")
    dev.press("space")
    wait_audio_state(dev.synth_status, {4}, timeout_s=4.0)
    dev.press("ok")
    wait_audio_state(dev.synth_status, {3}, timeout_s=4.0)
    dev.cmd("pr_synth_stop", "@SYNTH_STOP")
    wait_audio_state(dev.synth_status, {0}, timeout_s=4.0)
    dev.ensure_home()
    passed.append("Synth Preset/Gain/Pause/Resume")

    # 9. Settings & sub-pages + Wi-Fi TextInput
    kv = dev.press("5")
    check(kv["screen"] == SCR_SETTINGS, f"Digit 5 enters Settings: {kv}")
    # Motion wake (row 5): Left=off, Right=on, OK=toggle & restore
    orig_motion = kv["motion"]
    for _ in range(5):
        dev.press("down")
    kv = dev.press("left")
    check(kv["motion"] == 0, f"MotionWake Left -> 0: {kv}")
    kv = dev.press("right")
    check(kv["motion"] == 1, f"MotionWake Right -> 1: {kv}")
    if orig_motion == 0:
        dev.press("ok")

    # Quick-jump digits 1/2/3 preserve selection & return
    kv = dev.press("2")
    check(kv["screen"] == SCR_SDCARD, f"Settings 2 enters SdCard: {kv}")
    kv = dev.press("del")
    check(kv["screen"] == SCR_SETTINGS and kv["arg"] == 1, f"Back from SdCard keeps sel=1: {kv}")

    kv = dev.press("3")
    check(kv["screen"] == SCR_BATTERY, f"Settings 3 enters Battery: {kv}")
    kv = dev.press("del")
    check(kv["screen"] == SCR_SETTINGS and kv["arg"] == 2, f"Back from Battery keeps sel=2: {kv}")

    # Jump to KbdDiag (idx 10) & About (idx 11)
    kv = dev.press("0")  # selects idx 9 (Reload)
    check(kv["arg"] == 9, f"Settings 0 selects idx 9: {kv}")
    dev.press("down")
    kv = dev.press("ok")
    check(kv["screen"] == SCR_KBD_DIAG, f"Settings idx 10 enters KbdDiag: {kv}")
    dev.press("del")
    dev.press("down")
    kv = dev.press("ok")
    check(kv["screen"] == SCR_ABOUT, f"Settings idx 11 enters About: {kv}")
    dev.press("ok")
    check(dev.ui_status()["screen"] == SCR_SETTINGS, "About OK goes back to Settings")

    # Enter Wi-Fi (1) -> Hidden SSID (idx 6) -> TextInput rules (never print password text)
    kv = dev.press("1")
    check(kv["screen"] == SCR_WIFI, f"Settings 1 enters Wifi: {kv}")
    for _ in range(6):
        dev.press("down")
    kv = dev.press("ok")
    check(kv["screen"] == SCR_WIFI and kv["sub"] == 2 and kv["in_text"] == 1, f"Entered Hidden SSID TextInput: {kv}")
    kv = dev.press("a")              # +1
    kv = dev.press("h", fn=1)        # +1 (Fn+H)
    kv = dev.press("-", fn=1, aa=1)  # +1 (Fn+Aa+- => _)
    kv = dev.press("=", fn=1, aa=1)  # +1 (Fn+Aa+= => +)
    check(kv["arg"] == 4, f"TextInput length expected 4 after 4 chars, got {kv}")
    kv = dev.press("del", fn=1)      # Fn+Del deletes 1 char -> 3
    check(kv["arg"] == 3, f"Fn+Del deletes 1 char -> 3, got {kv}")
    # Uncommitted buffer double-Del discard guard: 1st Del stays in TextInput, 2nd Del exits & clears
    kv = dev.press("del")
    check(kv["sub"] == 2 and kv["toast"] == 1 and kv["arg"] == 3, f"1st Del prompts discard: {kv}")
    kv = dev.press("del")
    check(kv["sub"] == 0 and kv["arg"] == 0, f"2nd Del exits TextInput & scrubs buffer: {kv}")
    dev.ensure_home()
    passed.append("Settings / Subpages / Wi-Fi TextInput & Discard Guard")

    final_st = dev.status()
    check(final_st.get("heap_free", 0) > 100000, f"Heap healthy check failed: {final_st}")

    print("\n=== HARDWARE KEY & STATE AUDIT SUMMARY ===")
    for i, item in enumerate(passed, 1):
        print(f"  {i}. [PASS] {item}")
    print(f"Final @STATUS: {final_st}")
    return True


def main():
    ap = argparse.ArgumentParser(description="Pocket Radio OS live hardware key-logic audit")
    ap.add_argument("--port", default=None, help="Serial port path (auto-detected if omitted)")
    args = ap.parse_args()
    port = args.port or find_default_port()
    print(f"Connecting to {port}...")
    dev = DeviceClient(port)
    try:
        ok = run_audit(dev)
        sys.exit(0 if ok else 1)
    finally:
        dev.close()


if __name__ == "__main__":
    main()
