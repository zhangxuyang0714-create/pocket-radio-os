#!/usr/bin/env python3
"""
Pocket Radio OS - Offline 2bpp Chinese Bitmap Font Generator & Preview Renderer.

Generates:
  - main/ui/font/zh_font_data.c
  - tools/fontgen/out/glyph_coverage.txt
  - tools/fontgen/out/font_size_report.json
  - tools/fontgen/out/preview_home.png
  - tools/fontgen/out/preview_settings.png
  - tools/fontgen/out/preview_help.png
"""

from __future__ import annotations

import bisect
import glob
import hashlib
import json
import os
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Set, Tuple

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont


REPO_ROOT = Path(__file__).resolve().parents[2]
FONT_PATH = REPO_ROOT / "tools" / "fontgen" / "cache" / "NotoSansSC-Regular.otf"
I18N_DIR = REPO_ROOT / "assets" / "i18n"
SD_PAYLOAD_DIR = REPO_ROOT / "sd_payload" / "pocketradio"
SPEC_PATH = REPO_ROOT / "docs" / "SPEC_V2.md"
OUT_C_PATH = REPO_ROOT / "main" / "ui" / "font" / "zh_font_data.c"
OUT_DIR = REPO_ROOT / "tools" / "fontgen" / "out"

CHINESE_PUNCT = "，。！？；：“”‘’（）【】《》、—·…"
SYMBOLS = "…□·／▶↑↓←→–"
FALLBACK_CODEPOINT = 0x25A1  # □
ELLIPSIS_CODEPOINT = 0x2026  # …


@dataclass
class GlyphRecord:
    codepoint: int
    offset: int
    width: int
    height: int
    x_offset: int
    y_offset: int
    advance: int
    packed: bytes
    levels: List[int]  # unpacked 0..3 levels for preview rendering


@dataclass
class FontFace:
    size_px: int
    line_height: int
    top_trim: int
    glyphs: List[GlyphRecord]
    codepoints: List[int]
    bitmap_blob: bytes


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def extract_strings_recursive(obj, out: List[str]) -> None:
    if isinstance(obj, str):
        out.append(obj)
    elif isinstance(obj, dict):
        for v in obj.values():
            extract_strings_recursive(v, out)
    elif isinstance(obj, list):
        for item in obj:
            extract_strings_recursive(item, out)


def extract_sd_fields_recursive(obj, out: List[Tuple[str, str]]) -> None:
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k in ("name", "name_zh", "region") and isinstance(v, str):
                out.append((k, v))
            else:
                extract_sd_fields_recursive(v, out)
    elif isinstance(obj, list):
        for item in obj:
            extract_sd_fields_recursive(item, out)


def load_i18n_chars() -> Tuple[Set[str], List[str], Dict[str, Set[str]]]:
    """Read all string values from assets/i18n/*.json, or fallback to SPEC_V2.md §5."""
    chars: Set[str] = set()
    sources: List[str] = []
    per_source: Dict[str, Set[str]] = {}

    json_files = sorted(I18N_DIR.glob("*.json"))
    if json_files:
        for jf in json_files:
            data = json.loads(jf.read_text(encoding="utf-8-sig"))
            strings: List[str] = []
            extract_strings_recursive(data, strings)
            rel = str(jf.relative_to(REPO_ROOT))
            sources.append(rel)
            s_chars: Set[str] = set()
            for s in strings:
                s_chars.update(s)
            per_source[rel] = s_chars
            chars.update(s_chars)
    else:
        if not SPEC_PATH.exists():
            raise FileNotFoundError(f"Neither assets/i18n/*.json nor {SPEC_PATH} found.")
        spec_text = SPEC_PATH.read_text(encoding="utf-8")
        m = re.search(r"## 5\..*?```json\s*(\{.*?\})\s*```", spec_text, re.S)
        if not m:
            raise RuntimeError("Could not locate §5 initial JSON dictionary in SPEC_V2.md")
        data = json.loads(m.group(1))
        strings = []
        extract_strings_recursive(data, strings)
        rel = "docs/SPEC_V2.md#section-5"
        sources.append(rel)
        s_chars = set()
        for s in strings:
            s_chars.update(s)
        per_source[rel] = s_chars
        chars.update(s_chars)

    return chars, sources, per_source


def load_sd_payload_chars() -> Tuple[Set[str], List[str], Dict[str, Set[str]]]:
    """Read name_zh and region fields from sd_payload/pocketradio/**/*.json."""
    chars: Set[str] = set()
    sources: List[str] = []
    per_source: Dict[str, Set[str]] = {}

    for p_str in sorted(glob.glob(str(SD_PAYLOAD_DIR / "**" / "*.json"), recursive=True)):
        p = Path(p_str)
        data = json.loads(p.read_text(encoding="utf-8-sig"))
        fields: List[Tuple[str, str]] = []
        extract_sd_fields_recursive(data, fields)
        rel = str(p.relative_to(REPO_ROOT))
        sources.append(rel)
        s_chars: Set[str] = set()
        for _, val in fields:
            s_chars.update(val)
        per_source[rel] = s_chars
        chars.update(s_chars)

    return chars, sources, per_source


def gb2312_level1_chars() -> List[str]:
    """Decode GB2312 Level-1 Hanzi in 0xB0A1..0xD7FE."""
    res: List[str] = []
    for b1 in range(0xB0, 0xD8):
        for b2 in range(0xA1, 0xFF):
            try:
                res.append(bytes([b1, b2]).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    return res


def extended_cjk_chars(
    cmap: Dict[int, str],
    base_chars: Set[str],
) -> Set[str]:
    """Build broad S12/S16 coverage for ICY StreamTitle while preserving S12(16px)/S16(20px) line heights."""
    candidates: Set[str] = set()

    def add_pair_encoding(enc: str, b1_range: range, b2_ranges: List[range], max_pair: Optional[int] = None) -> None:
        for b1 in b1_range:
            for r in b2_ranges:
                for b2 in r:
                    if max_pair is not None and ((b1 << 8) | b2) > max_pair:
                        continue
                    try:
                        ch = bytes([b1, b2]).decode(enc)
                        if len(ch) == 1 and ord(ch) in cmap:
                            candidates.add(ch)
                    except UnicodeDecodeError:
                        pass

    # GB2312 Level 1 + Level 2 (6,763 Simplified Hanzi)
    add_pair_encoding("gb2312", range(0xB0, 0xF8), [range(0xA1, 0xFF)])
    # Big5 Level-1 Traditional Hanzi (0xA440..0xC67E)
    add_pair_encoding("big5", range(0xA4, 0xC7), [range(0x40, 0x7F), range(0xA1, 0xFF)], max_pair=0xC67E)
    # JIS X 0208 Level-1 Kanji (~2,965 chars; covers Japanese FM stations/titles)
    add_pair_encoding("euc_jp", range(0xB0, 0xD0), [range(0xA1, 0xFF)])

    # Japanese Hiragana + Katakana + CJK punctuation + Fullwidth ASCII + Latin-1 diacritics
    cp_ranges = [
        range(0x00A0, 0x0100),  # Latin-1 Supplement (Café, Dvořák/umlauts/accents, °, ×, ÷)
        range(0x3000, 0x301F),  # CJK symbols & punctuation
        range(0x3041, 0x30A0),  # Hiragana
        range(0x30A1, 0x3100),  # Katakana (includes ・ and ー)
        range(0xFF01, 0xFF5F),  # Fullwidth ASCII punctuation & letters
    ]
    for r in cp_ranges:
        for cp in r:
            if cp != 0x00AD and cp in cmap:
                candidates.add(chr(cp))

    for ch in "♪♫★☆℃℉•✓™©®–—’‘“”•…~":
        if ord(ch) in cmap:
            candidates.add(ch)

    pf12 = ImageFont.truetype(str(FONT_PATH), 12)
    pf16 = ImageFont.truetype(str(FONT_PATH), 16)
    min12 = min(pf12.getbbox(c)[1] for c in base_chars if pf12.getbbox(c))
    max12 = max(pf12.getbbox(c)[3] for c in base_chars if pf12.getbbox(c))
    min16 = min(pf16.getbbox(c)[1] for c in base_chars if pf16.getbbox(c))
    max16 = max(pf16.getbbox(c)[3] for c in base_chars if pf16.getbbox(c))

    out: Set[str] = set()
    for ch in candidates:
        b12 = pf12.getbbox(ch)
        b16 = pf16.getbbox(ch)
        if b12 and (b12[1] < min12 or b12[3] > max12):
            continue
        if b16 and (b16[1] < min16 or b16[3] > max16):
            continue
        out.add(ch)
    return out


def validate_cmap_and_required(
    cmap: Dict[int, str],
    required_by_source: Dict[str, Set[str]],
    all_target_chars: Set[str],
) -> None:
    errors: List[str] = []

    for src, ch_set in required_by_source.items():
        for ch in sorted(ch_set, key=ord):
            cp = ord(ch)
            if cp < 0x20:
                errors.append(f"[{src}] Control character U+{cp:04X} not allowed in UI/SD strings")
                continue
            if cp not in cmap:
                errors.append(f"[{src}] Missing glyph in NotoSansSC-Regular.otf: '{ch}' (U+{cp:04X})")

    for ch in sorted(all_target_chars, key=ord):
        cp = ord(ch)
        if cp not in cmap:
            errors.append(f"[charset] Missing glyph in NotoSansSC-Regular.otf: '{ch}' (U+{cp:04X})")

    for special_cp, label in ((FALLBACK_CODEPOINT, "fallback □"), (ELLIPSIS_CODEPOINT, "ellipsis …")):
        if special_cp not in cmap:
            errors.append(f"[required] Missing {label} (U+{special_cp:04X}) in NotoSansSC-Regular.otf")

    if errors:
        sys.stderr.write("ERROR: Glyph coverage validation failed:\n")
        for err in errors[:50]:
            sys.stderr.write(f"  - {err}\n")
        if len(errors) > 50:
            sys.stderr.write(f"  ... and {len(errors) - 50} more errors.\n")
        sys.exit(1)


def rasterize_face(font_path: Path, size_px: int, chars: Iterable[str]) -> FontFace:
    pf = ImageFont.truetype(str(font_path), size_px)
    sorted_chars = sorted(set(chars), key=ord)

    raw_items = []
    min_y = 999
    max_y = -999

    for ch in sorted_chars:
        cp = ord(ch)
        bbox = pf.getbbox(ch)
        adv = max(1, int(round(pf.getlength(ch))))
        if bbox is None or bbox[2] <= bbox[0] or bbox[3] <= bbox[1]:
            raw_items.append((cp, ch, None, None, adv))
        else:
            mask = pf.getmask(ch, mode="L")
            min_y = min(min_y, bbox[1])
            max_y = max(max_y, bbox[3])
            raw_items.append((cp, ch, bbox, mask, adv))

    if min_y == 999:
        min_y = 0
        max_y = size_px

    top_trim = min_y
    line_height = max(size_px, max_y - top_trim)

    glyphs: List[GlyphRecord] = []
    codepoints: List[int] = []
    bitmap_chunks: List[bytes] = []
    current_offset = 0

    for cp, ch, bbox, mask, adv in raw_items:
        if bbox is None or mask is None:
            glyphs.append(
                GlyphRecord(
                    codepoint=cp,
                    offset=current_offset,
                    width=0,
                    height=0,
                    x_offset=0,
                    y_offset=0,
                    advance=adv,
                    packed=b"",
                    levels=[],
                )
            )
            codepoints.append(cp)
            continue

        x0, y0, x1, y1 = bbox
        w = x1 - x0
        h = y1 - y0
        mw, mh = mask.size
        if mw != w or mh != h:
            raise RuntimeError(f"Mask/bbox mismatch for U+{cp:04X}: mask={mask.size} bbox={bbox}")

        raw_bytes = bytes(mask)
        levels = [(v * 3 + 127) // 255 for v in raw_bytes]

        packed = bytearray((len(levels) + 3) // 4)
        for idx, lv in enumerate(levels):
            shift = (3 - (idx & 3)) * 2
            packed[idx >> 2] |= (lv & 0x03) << shift

        packed_bytes = bytes(packed)
        x_off = max(-128, min(127, x0))
        y_off = max(-128, min(127, y0 - top_trim))
        if y_off < 0 or y_off + h > line_height:
            raise RuntimeError(
                f"Glyph U+{cp:04X} out of vertical line_height={line_height}: y_off={y_off}, h={h}"
            )

        glyphs.append(
            GlyphRecord(
                codepoint=cp,
                offset=current_offset,
                width=w,
                height=h,
                x_offset=x_off,
                y_offset=y_off,
                advance=adv,
                packed=packed_bytes,
                levels=levels,
            )
        )
        codepoints.append(cp)
        bitmap_chunks.append(packed_bytes)
        current_offset += len(packed_bytes)

    return FontFace(
        size_px=size_px,
        line_height=line_height,
        top_trim=top_trim,
        glyphs=glyphs,
        codepoints=codepoints,
        bitmap_blob=b"".join(bitmap_chunks),
    )


def verify_generated_faces(
    faces: Dict[int, FontFace],
    required_by_source: Dict[str, Set[str]],
) -> None:
    for size_px, face in faces.items():
        cp_set = set(face.codepoints)
        if FALLBACK_CODEPOINT not in cp_set or ELLIPSIS_CODEPOINT not in cp_set:
            sys.stderr.write(f"ERROR: Size {size_px} missing fallback □ or ellipsis …\n")
            sys.exit(1)
        for src, ch_set in required_by_source.items():
            for ch in sorted(ch_set, key=ord):
                cp = ord(ch)
                if cp not in cp_set:
                    sys.stderr.write(
                        f"ERROR: Size {size_px} missing glyph '{ch}' (U+{cp:04X}) required by {src}\n"
                    )
                    sys.exit(1)


def format_c_array_bytes(data: bytes, indent: str = "    ", cols: int = 16) -> str:
    if not data:
        return f"{indent}0x00"
    lines = []
    for i in range(0, len(data), cols):
        chunk = data[i : i + cols]
        lines.append(indent + ", ".join(f"0x{b:02x}" for b in chunk))
    return ",\n".join(lines)


def write_c_source(out_path: Path, faces: Dict[int, FontFace], otf_sha256: str) -> Dict[int, Dict[str, int]]:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    stats: Dict[int, Dict[str, int]] = {}

    parts: List[str] = [
        "/* Auto-generated by tools/fontgen/gen_font.py - DO NOT EDIT MANUALLY. */",
        f"/* Source: NotoSansSC-Regular.otf (SHA256: {otf_sha256}) */",
        "",
        "#include <stdint.h>",
        "#include <stddef.h>",
        "",
        "typedef struct {",
        "    uint32_t codepoint;",
        "    uint8_t  offset_0;",
        "    uint8_t  offset_1;",
        "    uint8_t  offset_2;",
        "    uint8_t  width;",
        "    uint8_t  height;",
        "    int8_t   x_offset;",
        "    int8_t   y_offset;",
        "    uint8_t  advance;",
        "} zh_glyph_rec_t;",
        "",
        "typedef struct {",
        "    uint8_t line_height;",
        "    uint32_t glyph_count;",
        "    const zh_glyph_rec_t* glyphs;",
        "    const uint8_t* bitmap_data;",
        "    uint32_t bitmap_bytes;",
        "} zh_font_face_t;",
        "",
    ]

    for size_px in (12, 16, 20):
        face = faces[size_px]
        index_bytes = len(face.glyphs) * 12
        bmp_bytes = len(face.bitmap_blob)
        stats[size_px] = {
            "glyph_count": len(face.glyphs),
            "index_bytes": index_bytes,
            "bitmap_bytes": bmp_bytes,
            "total_bytes": index_bytes + bmp_bytes + 16,  # +16 for face descriptor struct
            "line_height": face.line_height,
        }

        parts.append(f"static const uint8_t s_bitmap_{size_px}[{bmp_bytes}] = {{")
        parts.append(format_c_array_bytes(face.bitmap_blob))
        parts.append("};")
        parts.append("")
        parts.append(f"static const zh_glyph_rec_t s_glyphs_{size_px}[{len(face.glyphs)}] = {{")
        rec_lines = []
        for g in face.glyphs:
            o0 = g.offset & 0xFF
            o1 = (g.offset >> 8) & 0xFF
            o2 = (g.offset >> 16) & 0xFF
            rec_lines.append(
                f"    {{0x{g.codepoint:04X}u, 0x{o0:02x}, 0x{o1:02x}, 0x{o2:02x}, "
                f"{g.width}, {g.height}, {g.x_offset}, {g.y_offset}, {g.advance}}}"
            )
        parts.append(",\n".join(rec_lines))
        parts.append("};")
        parts.append("")
        parts.append(f"static const zh_font_face_t s_face_{size_px} = {{")
        parts.append(f"    {face.line_height},")
        parts.append(f"    {len(face.glyphs)}u,")
        parts.append(f"    s_glyphs_{size_px},")
        parts.append(f"    s_bitmap_{size_px},")
        parts.append(f"    {bmp_bytes}u")
        parts.append("};")
        parts.append("")

    parts.extend(
        [
            "const zh_font_face_t* zh_font_get_face(uint8_t size_px) {",
            "    switch (size_px) {",
            "        case 12: return &s_face_12;",
            "        case 16: return &s_face_16;",
            "        case 20: return &s_face_20;",
            "        default: return NULL;",
            "    }",
            "}",
            "",
        ]
    )

    out_path.write_text("\n".join(parts), encoding="utf-8")
    return stats


# --- Python Preview Renderer using EXACT generated 2bpp glyph bitmaps ---

def hex_to_rgb(h: str) -> Tuple[int, int, int]:
    h = h.lstrip("#")
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def blend_rgb(fg: Tuple[int, int, int], bg: Tuple[int, int, int], lv: int) -> Tuple[int, int, int]:
    if lv <= 0:
        return bg
    if lv >= 3:
        return fg
    if lv == 1:
        return (
            (bg[0] * 2 + fg[0] + 1) // 3,
            (bg[1] * 2 + fg[1] + 1) // 3,
            (bg[2] * 2 + fg[2] + 1) // 3,
        )
    return (
        (bg[0] + fg[0] * 2 + 1) // 3,
        (bg[1] + fg[1] * 2 + 1) // 3,
        (bg[2] + fg[2] * 2 + 1) // 3,
    )


def find_glyph(face: FontFace, cp: int) -> GlyphRecord:
    idx = bisect.bisect_left(face.codepoints, cp)
    if idx < len(face.codepoints) and face.codepoints[idx] == cp:
        return face.glyphs[idx]
    fb_idx = bisect.bisect_left(face.codepoints, FALLBACK_CODEPOINT)
    return face.glyphs[fb_idx]


def layout_text(face: FontFace, text: str, max_width: int = 0) -> Tuple[List[GlyphRecord], int]:
    glyphs = [find_glyph(face, ord(ch)) for ch in text]
    total_w = sum(g.advance for g in glyphs)
    if max_width > 0 and total_w > max_width:
        ell = find_glyph(face, ELLIPSIS_CODEPOINT)
        if ell.advance > max_width:
            return [], 0
        kept: List[GlyphRecord] = []
        acc = 0
        for g in glyphs:
            if acc + g.advance + ell.advance <= max_width:
                kept.append(g)
                acc += g.advance
            else:
                break
        kept.append(ell)
        return kept, acc + ell.advance
    return glyphs, total_w


def draw_text_bitmap(
    img: Image.Image,
    face: FontFace,
    x: int,
    y: int,
    text: str,
    fg_hex: str,
    bg_hex: str,
    align: str = "left",
    max_width: int = 0,
) -> int:
    glyphs, total_w = layout_text(face, text, max_width)
    if total_w <= 0:
        return 0

    if align == "right":
        start_x = x - total_w
    elif align == "center":
        start_x = x - total_w // 2
    else:
        start_x = x

    fg = hex_to_rgb(fg_hex)
    bg = hex_to_rgb(bg_hex)
    palette = [blend_rgb(fg, bg, lv) for lv in range(4)]

    pixels = img.load()
    W, H = img.size
    lh = face.line_height

    # Paint opaque background cell [start_x, start_x + total_w) x [y, y + lh)
    for py in range(max(0, y), min(H, y + lh)):
        for px in range(max(0, start_x), min(W, start_x + total_w)):
            pixels[px, py] = palette[0]

    # Composite glyphs with max level tracking inside box
    alpha_grid = [[0] * total_w for _ in range(lh)]
    cursor = 0
    for g in glyphs:
        if g.width > 0 and g.height > 0:
            for gy in range(g.height):
                dy = g.y_offset + gy
                if dy < 0 or dy >= lh:
                    continue
                for gx in range(g.width):
                    dx = cursor + g.x_offset + gx
                    if dx < 0 or dx >= total_w:
                        continue
                    lv = g.levels[gy * g.width + gx]
                    if lv > alpha_grid[dy][dx]:
                        alpha_grid[dy][dx] = lv
        cursor += g.advance

    for dy in range(lh):
        sy = y + dy
        if sy < 0 or sy >= H:
            continue
        for dx in range(total_w):
            lv = alpha_grid[dy][dx]
            if lv > 0:
                sx = start_x + dx
                if 0 <= sx < W:
                    pixels[sx, sy] = palette[lv]

    return total_w


def render_previews(faces: Dict[int, FontFace], out_dir: Path) -> List[str]:
    BG = "#191915"
    FG = "#E8DEC5"
    SUB = "#969384"
    ACCENT = "#E6AE60"
    DIV = "#464238"
    SEL_BG = "#26231B"

    f12 = faces[12]
    f16 = faces[16]
    f20 = faces[20]

    created: List[str] = []

    def new_canvas(title: str, right_tag: str = "") -> Image.Image:
        im = Image.new("RGB", (240, 135), hex_to_rgb(BG))
        draw = ImageDraw.Draw(im)
        draw_text_bitmap(im, f12, 9, 3, title, FG, BG, "left")
        if right_tag:
            draw_text_bitmap(im, f12, 212, 3, right_tag, SUB, BG, "right")
        # Simple battery icon at right (x=218..232, y=6..14)
        draw.rectangle([217, 6, 230, 13], outline=hex_to_rgb(FG))
        draw.rectangle([231, 8, 232, 11], fill=hex_to_rgb(FG))
        draw.rectangle([219, 8, 227, 11], fill=hex_to_rgb(ACCENT))
        # Divider y=20
        draw.line([0, 20, 239, 20], fill=hex_to_rgb(DIV))
        # Bottom divider y=114
        draw.line([0, 114, 239, 114], fill=hex_to_rgb(DIV))
        return im

    # 1. preview_home.png
    im_home = new_canvas("口袋电台")
    d_home = ImageDraw.Draw(im_home)
    home_rows = [
        ("01", "网络电台", "直播"),
        ("02", "环境声音", "离线"),
        ("03", "录音机", "本地"),
        ("04", "声音合成", "混音"),
        ("05", "系统设置", "配置"),
    ]
    for i, (num, label, tag) in enumerate(home_rows):
        ry = 24 + 18 * i
        selected = i == 0
        row_bg = SEL_BG if selected else BG
        if selected:
            d_home.rectangle([9, ry, 231, ry + 17], fill=hex_to_rgb(SEL_BG))
            d_home.rectangle([9, ry, 10, ry + 17], fill=hex_to_rgb(ACCENT))
        draw_text_bitmap(im_home, f12, 15, ry + 1, num, ACCENT if selected else SUB, row_bg, "left")
        draw_text_bitmap(im_home, f16, 38, ry - 1, label, ACCENT if selected else FG, row_bg, "left")
        draw_text_bitmap(im_home, f12, 231, ry + 1, tag, ACCENT if selected else SUB, row_bg, "right")
    draw_text_bitmap(im_home, f12, 9, 117, "数字键选择", SUB, BG, "left")
    draw_text_bitmap(im_home, f12, 231, 117, "就绪", ACCENT, BG, "right")
    p_home = out_dir / "preview_home.png"
    im_home.save(p_home)
    created.append(str(p_home.relative_to(REPO_ROOT)))

    # 2. preview_settings.png (also includes a 20px ambient sample row or pure settings per SPEC)
    im_set = new_canvas("系统设置", "1/2")
    d_set = ImageDraw.Draw(im_set)
    set_rows = [
        ("无线网络", "已连接"),
        ("存储卡", "已挂载"),
        ("定时停止", "30分钟"),
        ("自动熄屏", "120秒"),
        ("拿起亮屏", "开启"),
    ]
    for i, (k, v) in enumerate(set_rows):
        ry = 24 + 18 * i
        selected = i == 2
        row_bg = SEL_BG if selected else BG
        if selected:
            d_set.rectangle([9, ry, 231, ry + 17], fill=hex_to_rgb(SEL_BG))
            d_set.rectangle([9, ry, 10, ry + 17], fill=hex_to_rgb(ACCENT))
        draw_text_bitmap(im_set, f12, 14, ry + 1, k, ACCENT if selected else FG, row_bg, "left")
        draw_text_bitmap(im_set, f12, 229, ry + 1, v, ACCENT if selected else SUB, row_bg, "right")
    draw_text_bitmap(im_set, f12, 9, 117, "确认修改", SUB, BG, "left")
    draw_text_bitmap(im_set, f12, 231, 117, "返回", SUB, BG, "right")
    p_set = out_dir / "preview_settings.png"
    im_set.save(p_set)
    created.append(str(p_set.relative_to(REPO_ROOT)))

    # 3. preview_help.png (plus S20 verification sample in bottom/ambient or help)
    im_help = new_canvas("快捷键帮助", "1/2")
    d_help = ImageDraw.Draw(im_help)
    help_rows = [
        ("H", "打开或关闭快捷键帮助"),
        ("-", "全局主音量减"),
        ("=", "全局主音量加"),
        ("删除", "返回上一级"),
        ("空格", "播放暂停 / 录音暂停"),
    ]
    for i, (key_lbl, desc) in enumerate(help_rows):
        ry = 24 + 18 * i
        draw_text_bitmap(im_help, f12, 25, ry + 1, key_lbl, ACCENT, BG, "center", max_width=32)
        d_help.rectangle([9, ry + 1, 42, ry + 16], outline=hex_to_rgb(DIV))
        draw_text_bitmap(im_help, f12, 48, ry + 1, desc, FG, BG, "left", max_width=183)
    draw_text_bitmap(im_help, f12, 9, 117, "上下翻页", SUB, BG, "left")
    draw_text_bitmap(im_help, f12, 231, 117, "H键关闭", ACCENT, BG, "right")
    p_help = out_dir / "preview_help.png"
    im_help.save(p_help)
    created.append(str(p_help.relative_to(REPO_ROOT)))

    # Extra sanity check on S20 truncation/render in memory (not saved as extra clutter, just exercised)
    _tmp = Image.new("RGB", (240, 135), hex_to_rgb(BG))
    w20 = draw_text_bitmap(_tmp, f20, 10, 20, "夜晚雨声·雨夜小屋", FG, BG, "left", max_width=120)
    assert 0 < w20 <= 120

    return created


def main() -> int:
    if not FONT_PATH.exists():
        sys.stderr.write(f"ERROR: Font file not found: {FONT_PATH}\n")
        return 1

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    otf_sha256 = sha256_file(FONT_PATH)

    tt = TTFont(str(FONT_PATH))
    cmap = tt.getBestCmap()
    if not cmap:
        sys.stderr.write("ERROR: Could not read cmap from NotoSansSC-Regular.otf\n")
        return 1

    ui_chars, ui_sources, ui_per_src = load_i18n_chars()
    sd_chars, sd_sources, sd_per_src = load_sd_payload_chars()

    ascii_chars = {chr(c) for c in range(0x20, 0x7F)}
    punct_chars = set(CHINESE_PUNCT)
    sym_chars = set(SYMBOLS)
    gb1_list = gb2312_level1_chars()
    gb1_chars = set(gb1_list)
    mandatory_chars = ui_chars | sd_chars | ascii_chars | punct_chars | sym_chars
    base_full_chars = mandatory_chars | gb1_chars
    ext_cjk_chars = extended_cjk_chars(cmap, base_full_chars)
    full_cjk_chars = base_full_chars | ext_cjk_chars

    required_by_source: Dict[str, Set[str]] = {}
    required_by_source.update(ui_per_src)
    required_by_source.update(sd_per_src)

    # Hard-fail validation on source font cmap BEFORE rasterization
    validate_cmap_and_required(cmap, required_by_source, full_cjk_chars)

    faces = {
        12: rasterize_face(FONT_PATH, 12, full_cjk_chars),
        16: rasterize_face(FONT_PATH, 16, full_cjk_chars),
        20: rasterize_face(FONT_PATH, 20, mandatory_chars),
    }

    # Hard-fail validation AFTER rasterization across every target size
    verify_generated_faces(faces, required_by_source)

    stats = write_c_source(OUT_C_PATH, faces, otf_sha256)
    total_flash_bytes = sum(s["total_bytes"] for s in stats.values())

    previews = render_previews(faces, OUT_DIR)

    # Write glyph_coverage.txt
    cov_lines = [
        f"Font: {FONT_PATH.relative_to(REPO_ROOT)}",
        f"SHA256: {otf_sha256}",
        f"i18n sources: {', '.join(ui_sources)}",
        f"sd_payload sources: {', '.join(sd_sources)}",
        f"UI unique chars: {len(ui_chars)}",
        f"SD unique chars: {len(sd_chars)}",
        f"ASCII (0x20..0x7E): {len(ascii_chars)}",
        f"Punct + Symbols: {len(punct_chars | sym_chars)}",
        f"GB2312 Level-1 Hanzi: {len(gb1_list)}",
        f"Extended CJK + Kana + Latin1 (S12/S16): {len(ext_cjk_chars)}",
        "",
        "Validation: PASS (0 missing glyphs in i18n or sd_payload across S12/S16/S20)",
        "",
    ]
    for sz in (12, 16, 20):
        face = faces[sz]
        cov_lines.append(
            f"=== Size {sz}px: {len(face.glyphs)} glyphs, line_height={face.line_height}, "
            f"top_trim={face.top_trim}, total_bytes={stats[sz]['total_bytes']} ==="
        )
        chars_str = "".join(chr(cp) for cp in face.codepoints if cp >= 0x20)
        cov_lines.append(chars_str)
        cov_lines.append("")

    (OUT_DIR / "glyph_coverage.txt").write_text("\n".join(cov_lines), encoding="utf-8")

    report = {
        "font_file": str(FONT_PATH.relative_to(REPO_ROOT)),
        "font_sha256": otf_sha256,
        "format": "2bpp_anti_aliased",
        "sources": {
            "i18n": ui_sources,
            "sd_payload": sd_sources,
        },
        "counts": {
            "ui_unique_chars": len(ui_chars),
            "sd_unique_chars": len(sd_chars),
            "ascii_chars": len(ascii_chars),
            "punct_and_symbols": len(punct_chars | sym_chars),
            "gb2312_level1": len(gb1_list),
            "extended_cjk_s12_s16": len(ext_cjk_chars),
        },
        "sizes": {str(sz): stats[sz] for sz in (12, 16, 20)},
        "total_flash_bytes": total_flash_bytes,
        "previews": previews,
        "validation_passed": True,
    }
    (OUT_DIR / "font_size_report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )

    print(f"Generated {OUT_C_PATH.relative_to(REPO_ROOT)} successfully.")
    for sz in (12, 16, 20):
        s = stats[sz]
        print(
            f"  S{sz}: glyphs={s['glyph_count']}, index={s['index_bytes']}B, "
            f"bitmap={s['bitmap_bytes']}B, total={s['total_bytes']}B, line_height={s['line_height']}"
        )
    print(f"  Total Flash: {total_flash_bytes} bytes ({total_flash_bytes / 1024:.2f} KiB)")
    print(f"  Previews: {', '.join(previews)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
