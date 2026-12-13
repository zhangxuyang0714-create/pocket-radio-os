#!/usr/bin/env python3
"""Generate main/ui/i18n_zh.h from assets/i18n/zh_CN.json using stdlib only."""

import argparse
import json
import re
import sys
from pathlib import Path

KEY_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")

CPP_KEYWORDS = {
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor",
    "bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t",
    "class", "compl", "concept", "const", "consteval", "constexpr", "constinit",
    "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype",
    "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
    "explicit", "export", "extern", "false", "float", "for", "friend", "goto",
    "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept",
    "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private",
    "protected", "public", "register", "reinterpret_cast", "requires", "return",
    "short", "signed", "sizeof", "static", "static_assert", "static_cast",
    "struct", "switch", "template", "this", "thread_local", "throw", "true",
    "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
    "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
}


def cpp_ident(key: str) -> str:
    return f"{key}_" if key in CPP_KEYWORDS else key


def c_escape(text: str) -> str:
    out = []
    for ch in text:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    return "".join(out)


def render_header(data: dict) -> str:
    lines = [
        "// AUTO-GENERATED FILE — DO NOT EDIT DIRECTLY.",
        "// Source: assets/i18n/zh_CN.json",
        "// Generator: tools/i18n/gen_i18n.py",
        "#pragma once",
        "",
        "#include <stddef.h>",
        "",
        "namespace i18n {",
        "",
    ]
    for key, val in data.items():
        if not KEY_RE.match(key):
            raise ValueError(f"Invalid C++ identifier key: {key!r}")
        if not isinstance(val, str) or len(val) == 0:
            raise ValueError(f"Value for {key!r} must be a non-empty string")
        ident = cpp_ident(key)
        lines.append(f'inline constexpr const char* {ident} = "{c_escape(val)}";')

    lines.append("")
    lines.append(f"inline constexpr size_t kStringCount = {len(data)};")
    lines.append("inline constexpr const char* const kAllStrings[] = {")
    for key in data.keys():
        lines.append(f"    {cpp_ident(key)},")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace i18n")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate C++ i18n header from zh_CN.json")
    repo_root = Path(__file__).resolve().parents[2]
    parser.add_argument(
        "--input",
        type=Path,
        default=repo_root / "assets" / "i18n" / "zh_CN.json",
        help="Input JSON dictionary path",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=repo_root / "main" / "ui" / "i18n_zh.h",
        help="Output C++ header path",
    )
    parser.add_argument("--check", action="store_true", help="Verify output is up-to-date")
    args = parser.parse_args()

    raw = args.input.read_text(encoding="utf-8")
    data = json.loads(raw)
    if not isinstance(data, dict):
        print("Error: root JSON must be an object", file=sys.stderr)
        return 1

    rendered = render_header(data)
    if args.check:
        if not args.output.exists() or args.output.read_text(encoding="utf-8") != rendered:
            print(f"Out of date: {args.output}", file=sys.stderr)
            return 1
        print(f"i18n header up-to-date ({len(data)} strings)")
        return 0

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(rendered, encoding="utf-8")
    print(f"Generated {args.output} ({len(data)} strings)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
