#!/usr/bin/env python3
"""PLAN-015: turn MotoNav's already-generated cruise C++ arrays into raw binaries for HYC.

The source firmware ships cruise_bg.cpp / cruise_bg2.cpp (uint16_t[466*466], RGB565) and cruise_glow.cpp
(uint8_t[34105*2], sequential [run-1][alpha] RLE). They were generated from the source JPEG/PNG by that
project's Pillow-based tools, which are not needed here: this script just parses the hex literals out of the
committed arrays and writes little-endian raw files that figos embeds with EMBED_FILES.

No Pillow / numpy required. Run from anywhere inside the workspace:
    python HYC/tools/gen_cruise_assets.py
Outputs (HYC/components/figos/assets/images/):
    cruise_bg0.bin   466*466*2 = 434312 bytes   uint16_t RGB565, row-major
    cruise_bg1.bin   466*466*2 = 434312 bytes
    cruise_glow.bin  34105*2   = 68210  bytes   RLE pairs, row-major
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent          # workspace root (…/CarDashboard)
SRC = ROOT / "MotoNav-1.75C-IDF" / "main" / "app" / "resources"
OUT = ROOT / "HYC" / "components" / "figos" / "assets" / "images"
W = H = 466
PIXELS = W * H
SEGMENTS = 34105


def hexes(name):
    p = SRC / name
    if not p.exists():
        sys.exit("missing source array: %s" % p)
    s = p.read_text(encoding="utf-8")
    return [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", s)]


def write_u16(name, values, count, path):
    if len(values) != count:
        sys.exit("%s: expected %d values, got %d" % (name, count, len(values)))
    out = bytearray()
    for v in values:
        if v < 0 or v > 0xFFFF:
            sys.exit("%s: value out of uint16: %d" % (name, v))
        out += v.to_bytes(2, "little")
    path.write_bytes(out)
    print("%s: %d bytes" % (path.name, len(out)))


def write_u8(name, values, count, path):
    if len(values) != count:
        sys.exit("%s: expected %d values, got %d" % (name, count, len(values)))
    out = bytearray()
    for v in values:
        if v < 0 or v > 0xFF:
            sys.exit("%s: value out of uint8: %d" % (name, v))
        out.append(v)
    path.write_bytes(out)
    print("%s: %d bytes" % (path.name, len(out)))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    write_u16("cruise_bg.cpp", hexes("cruise_bg.cpp"), PIXELS, OUT / "cruise_bg0.bin")
    write_u16("cruise_bg2.cpp", hexes("cruise_bg2.cpp"), PIXELS, OUT / "cruise_bg1.bin")
    write_u8("cruise_glow.cpp", hexes("cruise_glow.cpp"), SEGMENTS * 2, OUT / "cruise_glow.bin")


if __name__ == "__main__":
    main()
