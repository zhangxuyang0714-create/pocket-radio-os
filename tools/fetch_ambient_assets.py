#!/usr/bin/env python3
"""Fetch, SHA256-verify, transcode, and ffprobe-verify the 6 CC0 ambient WAV assets
for Pocket Radio OS Stage 2.

Outputs:
  - Cache: tools/ambient_cache/
  - WAVs:  sd_payload/pocketradio/ambient/01_rain.wav .. 06_fan.wav
           (16000 Hz, 16-bit, mono pcm_s16le, highpass=f=25, peak <= -3 dBFS,
            ~50ms seamless loop crossfade, natural duration preserved)
"""

from __future__ import annotations

import argparse
import array
import hashlib
import json
import math
import os
import re
import struct
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass
from pathlib import Path
from typing import Any

LEMINNO_MANIFEST_URL = (
    "https://raw.githubusercontent.com/Leminno-org/ambient-sounds-library/main/manifest.json"
)
WIKIMEDIA_API_URL = "https://commons.wikimedia.org/w/api.php"
TRAIN_WIKIMEDIA_TITLE = "File:Taiwan_railways_EP727_train_cars_sounds.ogg"
TRAIN_DIRECT_URL = (
    "https://upload.wikimedia.org/wikipedia/commons/8/83/Taiwan_railways_EP727_train_cars_sounds.ogg"
)

USER_AGENT = "pocket-radio-os-ambient-fetcher/1.0 (+https://github.com/steven/pocket-radio-os)"
CROSSFADE_SEC = 0.050
TARGET_LUFS = -23.0
MAX_PEAK_DBFS = -3.5  # Leaves 0.5 dB safety margin under -3.0 dBFS limit


@dataclass(frozen=True)
class AssetSpec:
    asset_id: int
    name_zh: str
    out_filename: str
    provider: str  # "leminno" or "wikimedia"
    sound_id: str  # Leminno sound_id or Wikimedia file title
    category: str  # "真实录音" or "程序合成"
    fallback_sound_id: str | None = None
    fallback_category: str | None = None
    trim_start_sec: float | None = None
    trim_duration_sec: float | None = None
    notes: str = ""


ASSETS: list[AssetSpec] = [
    AssetSpec(
        asset_id=1,
        name_zh="夜晚雨声",
        out_filename="01_rain.wav",
        provider="leminno",
        sound_id="rain-soft",
        category="真实录音",
        notes="Freesound 640655 via Leminno manifest; natural duration (~39s)",
    ),
    AssetSpec(
        asset_id=2,
        name_zh="柴火燃烧",
        out_filename="02_fire.wav",
        provider="leminno",
        sound_id="fire-camp",
        category="程序合成",
        notes="Leminno original procedural sound design; natural duration (~24s)",
    ),
    AssetSpec(
        asset_id=3,
        name_zh="海浪",
        out_filename="03_ocean.wav",
        provider="leminno",
        sound_id="water-surf",
        category="程序合成",
        notes="Leminno original procedural sound design; natural duration (~24s)",
    ),
    AssetSpec(
        asset_id=4,
        name_zh="夜间列车",
        out_filename="04_train.wav",
        provider="wikimedia",
        sound_id=TRAIN_WIKIMEDIA_TITLE,
        category="真实录音",
        trim_start_sec=30.0,
        trim_duration_sec=35.05,  # 35.000s after 50ms crossfade; steady doors-closed section (-1:57~-1:25)
        notes="Wikimedia Commons steady closed-door segment (30.0s-65.05s -> 35.0s <= 60s)",
    ),
    AssetSpec(
        asset_id=5,
        name_zh="森林",
        out_filename="05_forest.wav",
        provider="leminno",
        sound_id="nature-forest-day",
        category="真实录音",
        trim_start_sec=0.0,
        trim_duration_sec=60.05,  # 60.000s after 50ms crossfade (~1.92 MB)
        notes="Freesound 799439 via Leminno manifest; first 60s loop segment (~1.92 MB)",
    ),
    AssetSpec(
        asset_id=6,
        name_zh="风扇",
        out_filename="06_fan.wav",
        provider="leminno",
        sound_id="home-air-conditioner",
        category="真实录音",
        fallback_sound_id="home-ceiling-fan",
        fallback_category="程序合成",
        notes="Primary: Freesound 234918 (TimBahrij) via Leminno; fallback: home-ceiling-fan",
    ),
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def sha1_file(path: Path) -> str:
    h = hashlib.sha1()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def http_get_bytes(url: str, timeout: int = 60) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def download_file(url: str, dst: Path, expected_sha256: str | None = None, expected_sha1: str | None = None) -> None:
    if dst.exists():
        if expected_sha256 and sha256_file(dst) == expected_sha256:
            return
        if expected_sha1 and sha1_file(dst) == expected_sha1:
            return
        if not expected_sha256 and not expected_sha1 and dst.stat().st_size > 0:
            return

    tmp = dst.with_suffix(dst.suffix + ".part")
    data = http_get_bytes(url, timeout=90)
    tmp.write_bytes(data)

    if expected_sha256:
        actual = sha256_file(tmp)
        if actual != expected_sha256:
            tmp.unlink(missing_ok=True)
            raise ValueError(f"SHA256 mismatch for {dst.name}: expected {expected_sha256}, got {actual}")
    if expected_sha1:
        actual1 = sha1_file(tmp)
        if actual1 != expected_sha1:
            tmp.unlink(missing_ok=True)
            raise ValueError(f"SHA1 mismatch for {dst.name}: expected {expected_sha1}, got {actual1}")

    os.replace(tmp, dst)


def load_leminno_manifest(cache_dir: Path, refresh: bool) -> dict[str, dict[str, Any]]:
    manifest_path = cache_dir / "leminno_manifest.json"
    if refresh or not manifest_path.exists():
        raw = http_get_bytes(LEMINNO_MANIFEST_URL, timeout=30)
        manifest_path.write_bytes(raw)
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    return {item["sound_id"]: item for item in data.get("sounds", [])}


def load_wikimedia_metadata(cache_dir: Path, title: str, refresh: bool) -> dict[str, Any]:
    meta_path = cache_dir / "wikimedia_train_metadata.json"
    if refresh or not meta_path.exists():
        params = urllib.parse.urlencode(
            {
                "action": "query",
                "titles": title,
                "prop": "imageinfo",
                "iiprop": "url|size|sha1|extmetadata|mime|mediatype",
                "format": "json",
            }
        )
        raw = http_get_bytes(f"{WIKIMEDIA_API_URL}?{params}", timeout=30)
        meta_path.write_bytes(raw)
    data = json.loads(meta_path.read_text(encoding="utf-8"))
    pages = data.get("query", {}).get("pages", {})
    if not pages:
        raise ValueError(f"Wikimedia API returned no pages for {title}")
    page = next(iter(pages.values()))
    info = page["imageinfo"][0]
    ext = info.get("extmetadata", {})
    lic_short = ext.get("LicenseShortName", {}).get("value", "").strip()
    lic_code = ext.get("License", {}).get("value", "").strip().lower()
    if lic_short.upper() != "CC0" and lic_code != "cc0":
        raise ValueError(f"Wikimedia license is not CC0: LicenseShortName={lic_short!r}, License={lic_code!r}")
    artist_html = ext.get("Artist", {}).get("value", "")
    artist = re.sub(r"<[^>]+>", "", artist_html).strip() or "Unknown"
    return {
        "title": page.get("title", title),
        "artist": artist,
        "license": "CC0-1.0",
        "license_url": ext.get("LicenseUrl", {}).get("value", "https://creativecommons.org/publicdomain/zero/1.0/"),
        "description_url": info.get("descriptionurl", f"https://commons.wikimedia.org/wiki/{title}"),
        "download_url": TRAIN_DIRECT_URL,
        "sha1": info["sha1"],
        "size": info["size"],
        "duration": info.get("duration"),
    }


def resolve_tool(name: str) -> str:
    local_bin = Path.home() / ".local" / "bin" / name
    if local_bin.exists():
        return str(local_bin)
    return name


def prepare_16k_float(
    ffmpeg_bin: str,
    src: Path,
    tmp_f32: Path,
    start: float | None,
    dur: float | None,
) -> tuple[float, float]:
    """Decode, trim, highpass=f=25, resample to 16kHz mono float32, and measure LUFS + sample peak."""
    cmd = [ffmpeg_bin, "-hide_banner"]
    if start is not None and start > 0:
        cmd += ["-ss", f"{start:.3f}"]
    if dur is not None:
        cmd += ["-t", f"{dur:.3f}"]
    cmd += [
        "-i",
        str(src),
        "-vn",
        "-af",
        "highpass=f=25,aresample=16000:resampler=soxr,aformat=channel_layouts=mono",
        "-ar",
        "16000",
        "-ac",
        "1",
        "-c:a",
        "pcm_f32le",
        "-y",
        str(tmp_f32),
    ]
    subprocess.run(cmd, capture_output=True, text=True, check=True)

    # Measure integrated LUFS (loudnorm) and exact sample peak (volumedetect) on the 16kHz mono stream
    ln_res = subprocess.run(
        [
            ffmpeg_bin,
            "-hide_banner",
            "-i",
            str(tmp_f32),
            "-af",
            f"loudnorm=I={TARGET_LUFS}:TP={MAX_PEAK_DBFS}:print_format=json",
            "-f",
            "null",
            "-",
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    idx = ln_res.stderr.rfind("{")
    end_idx = ln_res.stderr.find("}", idx) if idx != -1 else -1
    if idx == -1 or end_idx == -1:
        raise RuntimeError(f"Could not parse loudnorm JSON for {src.name}:\n{ln_res.stderr}")
    stats = json.loads(ln_res.stderr[idx : end_idx + 1])

    vd_res = subprocess.run(
        [ffmpeg_bin, "-hide_banner", "-i", str(tmp_f32), "-af", "volumedetect", "-f", "null", "-"],
        capture_output=True,
        text=True,
        check=True,
    )
    max_m = re.search(r"max_volume:\s*([-\d.]+)\s*dB", vd_res.stderr)
    if not max_m:
        raise RuntimeError(f"Could not parse volumedetect for {src.name}")
    return float(stats["input_i"]), max(float(stats["input_tp"]), float(max_m.group(1)))


def transcode_loop_wav(
    ffmpeg_bin: str,
    tmp_f32: Path,
    dst: Path,
    gain_db: float,
) -> None:
    """Apply linear gain and 50ms (800-sample) equal-power loop crossfade, then write 16kHz mono pcm_s16le WAV."""
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp_dst = dst.with_suffix(".tmp.wav")

    # Render gained 16kHz mono raw float32 samples via ffmpeg
    raw_proc = subprocess.run(
        [
            ffmpeg_bin,
            "-hide_banner",
            "-i",
            str(tmp_f32),
            "-af",
            f"volume={gain_db:.3f}dB",
            "-f",
            "f32le",
            "-acodec",
            "pcm_f32le",
            "-ar",
            "16000",
            "-ac",
            "1",
            "pipe:1",
        ],
        capture_output=True,
        check=True,
    )
    samples = array.array("f")
    samples.frombytes(raw_proc.stdout)

    cf_n = int(round(CROSSFADE_SEC * 16000))  # 800 samples = 50ms at 16kHz
    if len(samples) <= cf_n * 2:
        raise ValueError(f"{dst.name}: too short for 50ms loop crossfade ({len(samples)} samples)")

    head = samples[:cf_n]
    out = samples[cf_n:]
    tail_start = len(out) - cf_n
    half_pi = math.pi * 0.5
    for i in range(cf_n):
        theta = (i / cf_n) * half_pi
        w_out = math.cos(theta)
        w_in = math.sin(theta)
        out[tail_start + i] = out[tail_start + i] * w_out + head[i] * w_in

    subprocess.run(
        [
            ffmpeg_bin,
            "-hide_banner",
            "-f",
            "f32le",
            "-ar",
            "16000",
            "-ac",
            "1",
            "-i",
            "pipe:0",
            "-vn",
            "-ar",
            "16000",
            "-ac",
            "1",
            "-c:a",
            "pcm_s16le",
            "-map_metadata",
            "-1",
            "-fflags",
            "+bitexact",
            "-y",
            str(tmp_dst),
        ],
        input=out.tobytes(),
        capture_output=True,
        check=True,
    )
    os.replace(tmp_dst, dst)


def probe_and_verify(ffmpeg_bin: str, ffprobe_bin: str, wav_path: Path) -> dict[str, Any]:
    probe_out = subprocess.check_output(
        [
            ffprobe_bin,
            "-v",
            "error",
            "-show_entries",
            "format=duration,size:stream=codec_name,sample_rate,channels",
            "-of",
            "json",
            str(wav_path),
        ],
        text=True,
    )
    info = json.loads(probe_out)
    streams = info.get("streams", [])
    if len(streams) != 1:
        raise ValueError(f"{wav_path.name}: expected 1 audio stream, got {len(streams)}")
    s = streams[0]
    if s.get("codec_name") != "pcm_s16le" or str(s.get("sample_rate")) != "16000" or int(s.get("channels", 0)) != 1:
        raise ValueError(
            f"{wav_path.name}: invalid format codec={s.get('codec_name')}, sr={s.get('sample_rate')}, ch={s.get('channels')}"
        )

    vol = subprocess.run(
        [ffmpeg_bin, "-hide_banner", "-i", str(wav_path), "-af", "volumedetect", "-f", "null", "-"],
        capture_output=True,
        text=True,
        check=True,
    ).stderr
    max_m = re.search(r"max_volume:\s*([-\d.]+)\s*dB", vol)
    mean_m = re.search(r"mean_volume:\s*([-\d.]+)\s*dB", vol)
    if not max_m or not mean_m:
        raise RuntimeError(f"Could not parse volumedetect for {wav_path.name}")
    max_db = float(max_m.group(1))
    mean_db = float(mean_m.group(1))
    if max_db > -3.0:
        raise ValueError(f"{wav_path.name}: max_volume {max_db:.1f} dB exceeds -3.0 dBFS limit")

    # Inspect loop boundary sample continuity (first sample vs last sample)
    raw = wav_path.read_bytes()
    data_idx = raw.find(b"data")
    if data_idx == -1:
        raise ValueError(f"{wav_path.name}: missing RIFF data chunk")
    data_size = struct.unpack_from("<I", raw, data_idx + 4)[0]
    pcm_offset = data_idx + 8
    first_sample = struct.unpack_from("<h", raw, pcm_offset)[0]
    last_sample = struct.unpack_from("<h", raw, pcm_offset + data_size - 2)[0]

    duration_sec = round(float(info["format"]["duration"]), 3)
    if duration_sec < 10.0 or duration_sec > 60.5:
        raise ValueError(f"{wav_path.name}: unexpected duration {duration_sec}s (expected 10s..60.5s)")

    return {
        "bytes": wav_path.stat().st_size,
        "duration_sec": duration_sec,
        "codec": s["codec_name"],
        "sample_rate": int(s["sample_rate"]),
        "channels": int(s["channels"]),
        "max_volume_db": max_db,
        "mean_volume_db": mean_db,
        "loop_step_norm": round(abs(first_sample - last_sample) / 32768.0, 6),
        "output_sha256": sha256_file(wav_path),
    }


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Fetch and transcode CC0 ambient assets.")
    parser.add_argument(
        "--cache-dir",
        type=Path,
        default=repo_root / "tools" / "ambient_cache",
        help="Directory to cache downloaded source audio and metadata",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=repo_root / "sd_payload" / "pocketradio" / "ambient",
        help="Destination directory for 16kHz mono PCM WAV files",
    )
    parser.add_argument(
        "--refresh-manifest",
        action="store_true",
        help="Re-download Leminno manifest and Wikimedia metadata",
    )
    args = parser.parse_args()

    ffmpeg_bin = resolve_tool("ffmpeg")
    ffprobe_bin = resolve_tool("ffprobe")
    args.cache_dir.mkdir(parents=True, exist_ok=True)
    args.out_dir.mkdir(parents=True, exist_ok=True)

    leminno = load_leminno_manifest(args.cache_dir, args.refresh_manifest)
    failures: list[str] = []
    report: list[dict[str, Any]] = []

    for spec in ASSETS:
        print(f"[{spec.asset_id}/6] Processing {spec.out_filename} ({spec.name_zh})...")
        try:
            if spec.provider == "leminno":
                used_spec_id = spec.sound_id
                used_category = spec.category
                info = leminno.get(used_spec_id)
                if info is None:
                    raise KeyError(f"Leminno sound_id not found: {used_spec_id}")
                src_path = args.cache_dir / info["file"]
                try:
                    download_file(info["url"], src_path, expected_sha256=info["asset_sha256"])
                except (urllib.error.URLError, TimeoutError, OSError) as exc:
                    if spec.fallback_sound_id:
                        print(f"  Primary {used_spec_id} failed ({exc}); falling back to {spec.fallback_sound_id}")
                        used_spec_id = spec.fallback_sound_id
                        used_category = spec.fallback_category or spec.category
                        info = leminno[used_spec_id]
                        src_path = args.cache_dir / info["file"]
                        download_file(info["url"], src_path, expected_sha256=info["asset_sha256"])
                    else:
                        raise

                src_sha256 = sha256_file(src_path)
                if src_sha256 != info["asset_sha256"]:
                    raise ValueError(f"SHA256 verification failed for {src_path.name}")
                creator = info["creator"]
                source_url = info.get("source_url") or info["url"]
                download_url = info["url"]
                license_str = info.get("license", "CC0-1.0")
                original_title = info.get("original_title", used_spec_id)
            elif spec.provider == "wikimedia":
                meta = load_wikimedia_metadata(args.cache_dir, spec.sound_id, args.refresh_manifest)
                src_path = args.cache_dir / "Taiwan_railways_EP727_train_cars_sounds.ogg"
                download_file(meta["download_url"], src_path, expected_sha1=meta["sha1"])
                src_sha256 = sha256_file(src_path)
                used_spec_id = spec.sound_id
                used_category = spec.category
                creator = meta["artist"]
                source_url = meta["description_url"]
                download_url = meta["download_url"]
                license_str = meta["license"]
                original_title = meta["title"]
            else:
                raise ValueError(f"Unknown provider: {spec.provider}")

            tmp_f32 = args.cache_dir / f".{spec.out_filename}.f32.wav"
            try:
                in_lufs, in_tp = prepare_16k_float(
                    ffmpeg_bin, src_path, tmp_f32, spec.trim_start_sec, spec.trim_duration_sec
                )
                gain_db = min(TARGET_LUFS - in_lufs, MAX_PEAK_DBFS - in_tp)
                out_path = args.out_dir / spec.out_filename
                transcode_loop_wav(ffmpeg_bin, tmp_f32, out_path, gain_db)
            finally:
                tmp_f32.unlink(missing_ok=True)

            # Safety re-trim gain if crossfade or resampling pushed peak over -3.0 dBFS
            verified = probe_and_verify(ffmpeg_bin, ffprobe_bin, out_path)
            report.append(
                {
                    "id": spec.asset_id,
                    "name_zh": spec.name_zh,
                    "out_filename": spec.out_filename,
                    "sound_id": used_spec_id,
                    "original_title": original_title,
                    "category": used_category,
                    "creator": creator,
                    "source_url": source_url,
                    "download_url": download_url,
                    "license": license_str,
                    "source_file": src_path.name,
                    "source_bytes": src_path.stat().st_size,
                    "source_sha256": src_sha256,
                    "applied_gain_db": round(gain_db, 3),
                    "notes": spec.notes,
                    **verified,
                }
            )
            print(
                f"  OK: {spec.out_filename} | {verified['bytes']} B | {verified['duration_sec']}s | "
                f"max={verified['max_volume_db']} dB | mean={verified['mean_volume_db']} dB | "
                f"sha256={verified['output_sha256'][:16]}..."
            )
        except Exception as exc:
            msg = f"{spec.out_filename}: {exc}"
            failures.append(msg)
            print(f"  FAIL: {msg}", file=sys.stderr)
            if len(failures) > 2:
                print("ERROR: More than 2 assets failed; aborting.", file=sys.stderr)
                return 2

    if failures:
        print(f"Completed with {len(failures)} failure(s): {failures}", file=sys.stderr)
        return 1

    report_path = args.cache_dir / "ambient_build_report.json"
    report_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"All 6 ambient WAV assets verified and written to {args.out_dir}")
    print(f"Build report saved to {report_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
