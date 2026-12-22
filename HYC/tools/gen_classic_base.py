#!/usr/bin/env python3
"""PLAN-022 stage 3: convert res/classic.png and res/simple3dwhite.png to 466x466 RGB888 binaries for the dial bank.

The classic and simple3d face backgrounds are pre-made artwork (not rendered from scratch).
This script resizes each to panel resolution, composites alpha on black, and writes raw RGB888.

Run: python tools/gen_classic_base.py
Outputs:
  components/figos/assets/dials/classic_base.rgb888  (651,468 bytes)
  components/figos/assets/dials/simple3d_base.rgb888 (651,468 bytes)
"""
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    sys.exit("Pillow required: pip install Pillow")

ROOT = Path(__file__).resolve().parent.parent  # HYC/
SIZE = 466

JOBS = [
    (ROOT / "res" / "classic.png",       ROOT / "components" / "figos" / "assets" / "dials" / "classic_base.rgb888"),
    (ROOT / "res" / "simple3dwhite.png", ROOT / "components" / "figos" / "assets" / "dials" / "simple3d_base.rgb888"),
]


def convert(src: Path, dst: Path):
    if not src.exists():
        print(f"WARNING: {src} not found, skipping {dst.name}")
        return
    img = Image.open(src).convert("RGBA")
    img = img.resize((SIZE, SIZE), Image.LANCZOS)
    # Composite alpha on black
    bg = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 255))
    bg.alpha_composite(img)
    rgb = bg.convert("RGB")
    raw = rgb.tobytes("raw", "RGB")
    assert len(raw) == SIZE * SIZE * 3
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(raw)
    print(f"{dst.name}: {len(raw)} bytes ({SIZE}x{SIZE} RGB888)")
    # PNG preview
    preview = dst.with_suffix(".png")
    rgb.save(preview)
    print(f"  preview: {preview}")


def main():
    for src, dst in JOBS:
        convert(src, dst)


if __name__ == "__main__":
    main()
