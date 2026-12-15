# -*- coding: utf-8 -*-
"""Host preview: reproduce the firmware retained() composite at several speeds.
Reads baked cold/guide plates from halo_plate.cpp and applies the same palette +
polar-wedge maths as DialHalo.h, then writes PNGs. No firmware build needed.
Usage: python preview_frames.py [halo_plate.cpp] [out_dir]
"""
import re, sys, math, os
from PIL import Image

SIDE = 466
HALF = 233
RAD = math.pi / 180
START, SWEEP = -121.0, 242.0
RIM = 218.0
CAM_K = 1.05

SRC = sys.argv[1] if len(sys.argv) > 1 else "halo_plate.cpp"
OUT = sys.argv[2] if len(sys.argv) > 2 else "."
text = open(SRC, encoding="utf-8").read()

def parse(name):
    m = re.search(r"%s\[[^\]]*\] = \{(.*?)\n\};" % name, text, re.S)
    body = m.group(1)
    nums = [int(x, 16) if x.startswith("0x") else int(x) for x in re.findall(r"0x[0-9a-fA-F]+|-?\d+", body)]
    return nums

cold = parse("coldPlate")
guide = parse("guidePlate")
arc = parse("arcChords")
assert len(cold) == SIDE * SIDE and len(guide) == SIDE * SIDE, (len(cold), len(guide))
assert len(arc) == SIDE * 4, len(arc)

# hues table from halo_tables.inc (guide hue angle per speed 0..240)
_here = os.path.dirname(os.path.abspath(__file__))
_table = os.path.join(_here, "halo_tables.inc")
if not os.path.exists(_table):
    _table = os.path.join(_here, "..", "..", "main", "app", "src", "pages", "dials", "halo_tables.inc")
tinc = open(_table, encoding="utf-8").read()
hm = re.search(r"hues\[\] = \{(.*?)\n\};", tinc, re.S)
hues = [(int(a), int(b)) for a, b in re.findall(r"\{(\d+),(\d+)\}", hm.group(1))]
assert len(hues) >= 241, len(hues)

def rgb565(r, g, b):
    return ((r & 248) << 8) | ((g & 252) << 3) | (b >> 3)

def tint(h):
    def ch(x):
        v = (abs(x % 360 - 180) - 60) * 255 // 60
        return max(0, min(255, v))
    h %= 360
    return ch(h), ch(h + 240), ch(h + 120)

def palette(speed):
    h = hues[speed][0]
    tr, tg, tb = tint(h)
    lut = [0] * 2048
    for i in range(2048):
        base = (i & 63) * 4
        energy = max(0, (i >> 6) * 8 - base)
        lut[i] = rgb565(base + (tr * energy >> 8), base + (tg * energy >> 8), base + (tb * energy >> 8))
    return lut, h

def composite(speed):
    lut, hue = palette(speed)
    out = list(cold)
    angle = START + SWEEP * (speed / 240.0)
    slope = math.tan(angle * RAD)
    stop = math.tan(START * RAD)
    if angle > START:
        for y in range(SIDE):
            row = y * SIDE
            v = HALF - y - .5
            def cross(t):
                return int(max(0, min(SIDE, HALF + v * t)))
            q = arc[y*4:y*4+4]
            def light(left, right):
                for f, e in ((max(left, q[0]), min(right, q[2])), (max(left, q[3]), min(right, q[1]))):
                    for x in range(f, e):
                        out[row + x] = lut[guide[row + x]]
            if v > 0:
                if angle > -90:
                    light(0, SIDE if angle >= 90 else cross(slope))
            else:
                light(cross(slope) if angle < -90 else 0, cross(stop))
                if angle > 90:
                    light(cross(slope), SIDE)
    img = Image.new("RGB", (SIDE, SIDE))
    px = []
    for c in out:
        px.append(((c >> 11) & 31) * 255 // 31)
        px.append(((c >> 5) & 63) * 255 // 63)
        px.append((c & 31) * 255 // 31)
    img.putdata(list(zip(px[0::3], px[1::3], px[2::3])))
    return img, hue

for spd in (0, 40, 80, 120, 160, 200, 240):
    img, hue = composite(spd)
    path = os.path.join(OUT, "halo_speed_%03d.png" % spd)
    img.save(path)
    print("speed=%3d hue=%3d -> %s" % (spd, hue, path))
