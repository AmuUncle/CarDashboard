#!/usr/bin/env python3
"""PLAN-016: build the MotoNav dial resource bank for HYC.

The source firmware renders into RGB565. HYC's frame buffer is RGB888, so every colour pixel is expanded here, once,
at build time. Index maps (Halo guide/falloff, Summer material/outline) are not colours and stay as indices/coords.

Input : MotoNav-1.75C-IDF/main/app/resources + main/app/src/pages/dials
Output: HYC/components/figos/assets/dials/dial_bank.bin

Bank layout (little-endian):
  32-byte header: magic "HYCD", version, bank size, entry count, CRC32 over entries+data, reserved[3]
  32-byte entry per asset: id, type, offset, size, w, h, frames, CRC32 of the asset bytes
  data blobs, 4-byte aligned

Run: python HYC/tools/gen_dial_assets.py
"""
import re
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
SRC = ROOT / "MotoNav-1.75C-IDF" / "main" / "app" / "resources"
PAGES = ROOT / "MotoNav-1.75C-IDF" / "main" / "app" / "src" / "pages" / "dials"
OUT = ROOT / "HYC" / "components" / "figos" / "assets" / "dials"
BANK = OUT / "dial_bank.bin"

HEADER_SIZE = 32
ENTRY_SIZE = 32
VERSION = 1

# Entry ids must match fig_dial_art.h.
DOG_BACK, DOG_BLESS, DOG_WEATHER, DOG_DIGIT, DOG_WEEK, DOG_SYMBOL, DOG_TIME = range(7)
HALO_COLD, HALO_GUIDE, HALO_CHORDS, HALO_HUES, HALO_FALLOFF = range(7, 12)
SUMMER_MATERIAL, SUMMER_OUTLINE = 12, 13
DRIVER_FACES = 14
ENTRY_COUNT = 15

# Entry types: 0 RGB888, 1 RGBA8888, 2 uint16 index, 3 int16 coords, 4 uint8 index, 5 RGB888 frames.
T_RGB888, T_RGBA8888, T_U16, T_I16, T_U8, T_RGB_FRAMES = range(6)


def rgb565_to_rgb888(p):
    r = (p >> 11) & 0x1F
    g = (p >> 5) & 0x3F
    b = p & 0x1F
    return bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))


def text(name):
    p = SRC / name
    if not p.exists():
        sys.exit("missing source file: %s" % p)
    return p.read_text(encoding="utf-8")


def values_after(s, marker, count=None):
    i = s.find(marker)
    if i < 0:
        sys.exit("missing marker: %s" % marker)
    b = s.find("{", i)
    e = s.find("};", b)
    if b < 0 or e < 0:
        sys.exit("bad array near marker: %s" % marker)
    vals = [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|-?\d+", s[b + 1:e])]
    if count is not None and len(vals) != count:
        sys.exit("%s: expected %d values, got %d" % (marker, count, len(vals)))
    return vals


def rgb888_from_u16(vals):
    out = bytearray()
    for p in vals:
        out += rgb565_to_rgb888(p & 0xFFFF)
    return bytes(out)


def pack_u16(vals):
    return b"".join(struct.pack("<H", v & 0xFFFF) for v in vals)


def pack_i16(vals):
    return b"".join(struct.pack("<h", v if v < 0x8000 else v - 0x10000) for v in vals)


def pack_u8(vals):
    return bytes(v & 0xFF for v in vals)


def parse_dog():
    p = SRC / "dog_pack.bin"
    if not p.exists():
        sys.exit("missing %s" % p)
    b = p.read_bytes()
    if b[:4] != b"DOG2":
        sys.exit("bad DOG2 magic")
    ver, groups = struct.unpack_from("<HH", b, 4)
    if ver != 2 or groups != 7:
        sys.exit("unexpected DOG2 version/groups: %d/%d" % (ver, groups))
    table = 16
    meta = []
    for i in range(groups):
        off = table + i * 24
        gid, count, w, h, pal, offs, rle, rle_len = struct.unpack_from("<BxHHHIIII", b, off)
        if gid != i:
            sys.exit("DOG2 group id mismatch")
        meta.append((count, w, h, pal, offs, rle, rle_len))
    blobs = []
    for count, w, h, pal, offs, rle, rle_len in meta:
        palette = [struct.unpack_from("<H", b, pal + 2 * i)[0] for i in range(256)]
        offsets = [struct.unpack_from("<I", b, offs + 4 * i)[0] for i in range(count + 1)]
        if offsets[0] != 0 or offsets[-1] != rle_len:
            sys.exit("DOG2 offsets invalid")
        frames = bytearray()
        for k in range(count):
            rgba = bytearray(w * h * 4)
            pos, out = offsets[k], 0
            while pos < offsets[k + 1]:
                run = b[rle + pos] + 1
                ci = b[rle + pos + 1]
                if ci:
                    alpha = b[rle + pos + 2]
                    rgb = rgb565_to_rgb888(palette[ci])
                    for _ in range(run):
                        if out >= w * h:
                            sys.exit("DOG2 RLE overflow")
                        rgba[4 * out:4 * out + 4] = bytes((rgb[0], rgb[1], rgb[2], alpha))
                        out += 1
                    pos += 3
                else:
                    out += run
                    pos += 2
            if out != w * h:
                sys.exit("DOG2 frame pixel mismatch %d/%d" % (out, w * h))
            frames += rgba
        blobs.append((bytes(frames), w, h, count))
    return blobs


def parse_driver():
    p = SRC / "driver_faces.bin"
    if not p.exists():
        sys.exit("missing %s" % p)
    b = p.read_bytes()
    if b[:4] != b"DRVF":
        sys.exit("bad DRVF magic")
    count, size = struct.unpack_from("<HH", b, 6)
    if count != 3 or size <= 0:
        sys.exit("unexpected DRVF count/size: %d/%d" % (count, size))
    frames = bytearray()
    for i in range(count):
        off, n = struct.unpack_from("<II", b, 16 + i * 8)
        end = off + n
        rgb = bytearray(b"\xff\xff\xff" * (size * size))
        q, x, y = off, 0, 0
        while q < end and y < size:
            hb = b[q]
            q += 1
            run = (hb & 0x7F) + 1
            if hb & 0x80:
                color = struct.unpack_from("<H", b, q)[0]
                q += 2
                c = rgb565_to_rgb888(color)
                for _ in range(run):
                    if x >= size:
                        x = 0
                        y += 1
                    if y >= size:
                        break
                    rgb[3 * (y * size + x):3 * (y * size + x) + 3] = c
                    x += 1
            else:
                for _ in range(run):
                    if x >= size:
                        x = 0
                        y += 1
                    if y >= size:
                        break
        frames += rgb
    return bytes(frames), size, count


def parse_halo_tables():
    s = (PAGES / "halo_tables.inc").read_text(encoding="utf-8")
    hues = re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*\}", s[s.find("constexpr Colors hues"):s.find("constexpr uint8_t falloff")])
    if len(hues) != 241:
        sys.exit("unexpected halo hues count %d" % len(hues))
    hue_bytes = bytes(int(a) & 255 for a, _ in hues) + bytes(int(b) & 255 for _, b in hues)
    fall = values_after(s[s.find("constexpr uint8_t falloff"):], "falloff", 193)
    return hue_bytes, pack_u8(fall)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    halo = text("halo_plate.cpp")
    cold = rgb888_from_u16(values_after(halo, "const uint16_t coldPlate[", 466 * 466))
    guide = pack_u16(values_after(halo, "const uint16_t guidePlate[", 466 * 466))
    chords = pack_i16(values_after(halo, "const int16_t arcChords[", 466 * 4))

    summer = text("summer_tables.cpp")
    material = pack_u8(values_after(summer, "const uint8_t material[", 466 * 466))
    outline = pack_u16(values_after(summer, "const uint16_t outline[", 12 * 320 * 6))

    hues, falloff = parse_halo_tables()
    dog = parse_dog()
    driver_frames, driver_size, driver_count = parse_driver()

    assets = []
    for entry_id, (blob, w, h, frames) in enumerate(dog):
        assets.append((entry_id, T_RGBA8888, blob, w, h, frames))
    assets += [
        (HALO_COLD, T_RGB888, cold, 466, 466, 1),
        (HALO_GUIDE, T_U16, guide, 466, 466, 1),
        (HALO_CHORDS, T_I16, chords, 466, 4, 1),
        (HALO_HUES, T_U8, hues, 241, 2, 1),
        (HALO_FALLOFF, T_U8, falloff, 193, 1, 1),
        (SUMMER_MATERIAL, T_U8, material, 466, 466, 1),
        (SUMMER_OUTLINE, T_U16, outline, 12 * 320, 6, 1),
        (DRIVER_FACES, T_RGB_FRAMES, driver_frames, driver_size, driver_size, driver_count),
    ]
    if len(assets) != ENTRY_COUNT:
        sys.exit("entry count mismatch: %d" % len(assets))

    data = bytearray()
    entries = bytearray()
    for entry_id, typ, blob, w, h, frames in assets:
        while len(data) % 4:
            data.append(0)
        off = HEADER_SIZE + ENTRY_SIZE * ENTRY_COUNT + len(data)
        entries += struct.pack("<8I", entry_id, typ, off, len(blob), w, h, frames, zlib.crc32(blob) & 0xFFFFFFFF)
        data += blob
    payload = bytes(entries) + bytes(data)
    crc = zlib.crc32(payload) & 0xFFFFFFFF
    header = struct.pack("<4s4I3I", b"HYCD", VERSION, HEADER_SIZE + ENTRY_SIZE * ENTRY_COUNT + len(data), ENTRY_COUNT, crc, 0, 0, 0)
    BANK.write_bytes(header + payload)
    print("%s: %d bytes, %d entries" % (BANK.name, len(header + payload), ENTRY_COUNT))
    for entry_id, typ, blob, w, h, frames in assets:
        print("  %2d type=%d %8d bytes %4dx%-4d frames=%d" % (entry_id, typ, len(blob), w, h, frames))


if __name__ == "__main__":
    main()
