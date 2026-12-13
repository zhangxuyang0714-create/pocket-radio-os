#!/usr/bin/env python3
"""Validate sd_payload/pocketradio JSON templates, generate SHA256 manifest,
and optionally copy templates incrementally to a mounted directory.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path, PurePosixPath


def is_safe_rel_path(val: str) -> bool:
    if not val or not isinstance(val, str):
        return False
    if val.startswith("/") or val.startswith("\\"):
        return False
    if ":" in val or "\\" in val:
        return False
    parts = PurePosixPath(val).parts
    if not parts or any(p in ("..", "") for p in parts):
        return False
    return True


def validate_json_file(path: Path, rel: str) -> None:
    raw = path.read_bytes()
    if raw.startswith(b"\xef\xbb\xbf"):
        raise ValueError(f"{rel}: UTF-8 BOM is not allowed")
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise ValueError(f"{rel}: invalid UTF-8 ({exc})") from exc

    data = json.loads(text)
    if not isinstance(data, dict):
        raise ValueError(f"{rel}: root JSON must be an object")
    if data.get("version") != 1:
        raise ValueError(f"{rel}: version must equal 1 (got {data.get('version')!r})")

    # Check any relative file paths inside JSON (e.g. ambient/library.json sounds[].file)
    def check_paths(node: object, loc: str) -> None:
        if isinstance(node, dict):
            if "file" in node:
                if not is_safe_rel_path(node["file"]):
                    raise ValueError(f"{rel}: unsafe relative path at {loc}.file: {node['file']!r}")
            for k, v in node.items():
                check_paths(v, f"{loc}.{k}")
        elif isinstance(node, list):
            for idx, item in enumerate(node):
                check_paths(item, f"{loc}[{idx}]")

    check_paths(data, "root")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Validate sd_payload templates and build manifest.")
    parser.add_argument(
        "--source",
        type=Path,
        default=repo_root / "sd_payload" / "pocketradio",
        help="Source sd_payload/pocketradio directory",
    )
    parser.add_argument(
        "--manifest",
        type=Path,
        default=repo_root / "tools" / "sd_payload_manifest.json",
        help="Output SHA256 manifest path",
    )
    parser.add_argument(
        "--dest",
        type=Path,
        default=None,
        help="Optional mounted destination directory for incremental template copy (never formats disks)",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="With --dest, overwrite existing destination files if SHA256 differs",
    )
    args = parser.parse_args()

    src_root = args.source.resolve()
    if not src_root.is_dir():
        print(f"Error: source directory does not exist: {src_root}", file=sys.stderr)
        return 1

    entries = []
    for fpath in sorted(p for p in src_root.rglob("*") if p.is_file()):
        rel = fpath.relative_to(src_root).as_posix()
        if not is_safe_rel_path(rel):
            print(f"Error: unsafe relative path: {rel}", file=sys.stderr)
            return 1
        if fpath.suffix.lower() == ".json":
            validate_json_file(fpath, rel)
        digest = sha256_file(fpath)
        entries.append({
            "path": rel,
            "size": fpath.stat().st_size,
            "sha256": digest,
        })

    manifest = {
        "version": 1,
        "root": "pocketradio",
        "file_count": len(entries),
        "files": entries,
    }
    args.manifest.parent.mkdir(parents=True, exist_ok=True)
    args.manifest.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"Validated {len(entries)} payload files -> {args.manifest}")

    if args.dest is not None:
        dest_root = args.dest
        if dest_root.exists() and not dest_root.is_dir():
            print(f"Error: --dest is not a directory: {dest_root}", file=sys.stderr)
            return 1
        # Ensure standard pocketradio subdirectories exist
        for sub in ("radio", "ambient", "recordings", "synth", "config", "fonts", "licenses"):
            (dest_root / sub).mkdir(parents=True, exist_ok=True)
        copied = 0
        skipped = 0
        for item in entries:
            src_file = src_root / item["path"]
            dst_file = dest_root / item["path"]
            dst_file.parent.mkdir(parents=True, exist_ok=True)
            if dst_file.exists():
                if not args.force or sha256_file(dst_file) == item["sha256"]:
                    skipped += 1
                    continue
            shutil.copy2(src_file, dst_file)
            copied += 1
        print(f"Incremental sync to {dest_root}: copied={copied}, skipped={skipped}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
