#!/usr/bin/env python3
"""Regenerate main/ui/font_zh_24.c from all non-ASCII text used in main/.

Whenever voice_words.c, ui.c or app_main.c gains new Chinese text, re-run:

    python tools/gen_font.py

Requires Node.js + lv_font_conv (npm i -g lv_font_conv, or an existing npx
cache entry). The script locates lv_font_conv.js automatically in the npx
cache; a system font (SimHei) is used as the glyph source.
"""
from __future__ import annotations

import glob
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FONTS = [
    (24, ROOT / "main" / "ui" / "font_zh_24.c", "font_zh_24"),
    (16, ROOT / "main" / "ui" / "font_zh_16.c", "font_zh_16"),
]
FONT_CANDIDATES = [
    r"C:\Windows\Fonts\simhei.ttf",
    r"C:\Windows\Fonts\msyh.ttc",
    "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
]

# Punctuation used by the UI that is not part of the CJK ranges.
EXTRA = set("\u00b7\u00d7\u00b0\u00b1\u2014\u2026\u201c\u201d\u2018\u2019")


def collect_symbols() -> str:
    chars: set[str] = set(EXTRA)
    for pattern in ("*.c", "*.h"):
        for path in (ROOT / "main").rglob(pattern):
            if path.name.startswith("font_zh_"):
                continue
            text = path.read_text(encoding="utf-8", errors="ignore")
            for ch in text:
                if ord(ch) > 127 and not ch.isspace():
                    chars.add(ch)
    return "".join(sorted(chars))


def find_node() -> str:
    node = shutil.which("node")
    if node:
        return node
    raise SystemExit("node not found on PATH")


def find_conv_js() -> str:
    home = pathlib.Path.home()
    patterns = [
        str(home / "AppData/Local/npm-cache/_npx/*/node_modules/lv_font_conv/lv_font_conv.js"),
        str(home / ".npm/_npx/*/node_modules/lv_font_conv/lv_font_conv.js"),
        str(home / "AppData/Roaming/npm/node_modules/lv_font_conv/lv_font_conv.js"),
    ]
    for pattern in patterns:
        hits = glob.glob(pattern)
        if hits:
            return hits[0]
    raise SystemExit(
        "lv_font_conv.js not found. Install it first: npm i -g lv_font_conv"
    )


def find_font() -> str:
    for candidate in FONT_CANDIDATES:
        if pathlib.Path(candidate).exists():
            return candidate
    raise SystemExit("No CJK font found; edit FONT_CANDIDATES in this script")


def main() -> int:
    symbols = collect_symbols()
    print(f"[gen_font] {len(symbols)} non-ASCII glyphs: {symbols}")

    node, conv, font = find_node(), find_conv_js(), find_font()
    for size, out, name in FONTS:
        cmd = [
            node, conv,
            "--font", font,
            "-r", "0x20-0x7E",
            "--symbols", symbols,
            "--size", str(size),
            "--bpp", "4",
            "--format", "lvgl",
            "--lv-include", "lvgl.h",
            "--lv-font-name", name,
            "-o", str(out),
        ]
        print(f"[gen_font] generating {name} ({size}px) ...")
        subprocess.run(cmd, check=True)
        print(f"[gen_font] wrote {out} ({out.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
