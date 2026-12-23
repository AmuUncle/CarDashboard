# Generates the boot splash (开屏图) embedded by EMBED_FILES and drawn by os.c's show_boot_splash().
"""PLAN-023: convert res/logo.png to a 466x466 RGB888 binary for the early boot splash.

The logo is drawn once after board_init/gfx_init, before voiceInit/BLE; it sits in the panel's
GRAM until nav_init's first frame replaces it. The source is NOT enlarged: it is composited at
its native size centred on a black 466x466 canvas (only shrunk if it exceeds the panel, and the
round panel crops the corners anyway).

Run: python tools/gen_splash.py
Output:
  components/figos/assets/images/boot_splash.bin  (651,468 bytes)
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
    (ROOT / "res" / "logo.png", ROOT / "components" / "figos" / "assets" / "images" / "boot_splash.bin"),
]


def convert(src: Path, dst: Path):
    if not src.exists():
        sys.exit(f"ERROR: {src} not found")
    img = Image.open(src).convert("RGBA")
    if img.width > SIZE or img.height > SIZE:      # never enlarge; shrink to fit only when oversized
        k = min(SIZE / img.width, SIZE / img.height)
        img = img.resize((round(img.width * k), round(img.height * k)), Image.LANCZOS)
    # Composite centred on black at the logo's own size
    bg = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 255))
    bg.alpha_composite(img, ((SIZE - img.width) // 2, (SIZE - img.height) // 2))
    rgb = bg.convert("RGB")
    raw = rgb.tobytes("raw", "RGB")
    assert len(raw) == SIZE * SIZE * 3
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(raw)
    print(f"{dst.name}: {len(raw)} bytes ({SIZE}x{SIZE} RGB888, logo {img.width}x{img.height} centred)")
    # PNG preview (the round crop is what the glass shows)
    preview = dst.with_suffix(".png")
    rgb.save(preview)
    print(f"  preview: {preview}")


def main():
    for src, dst in JOBS:
        convert(src, dst)


if __name__ == "__main__":
    main()
