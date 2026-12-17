#!/usr/bin/env python3
"""离线预览 DialDriver 表盘：按固件相同几何绘制三态，输出合成图核对布局。"""
import math
import os
import sys
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.abspath(os.path.join(HERE, os.pardir))
ROOT = os.path.abspath(os.path.join(TOOLS, os.pardir))
sys.path.insert(0, TOOLS)
from driver_pack import FACE_FILES, SRC_DIR, FACE_SIZE  # noqa: E402

S = 466
CX = CY = 233
WHITE = (255, 255, 255)
TICK_DARK = (74, 74, 80)
SUBTLE = (154, 154, 158)
LABEL = (58, 58, 64)
ORANGE = (255, 122, 26)
RED = (248, 40, 26)
EDGE = (215, 215, 220)
DIVIDER = (226, 226, 230)


def rgb565_to_rgb(c):
    return (((c >> 11) & 0x1F) << 3, ((c >> 5) & 0x3F) << 2, (c & 0x1F) << 3)


def tick_color(s):
    if s <= 40:
        return TICK_DARK
    if s <= 120:
        return (255, 176, 32)
    t = min(1.0, (s - 120) / 80.0)
    g = int(0xB0 + (0x2A - 0xB0) * t)
    b = int(0x20 + (0x1A - 0x20) * t)
    return (255, g, b)


def point(deg, r):
    a = math.radians(deg - 90)
    return CX + math.cos(a) * r, CY + math.sin(a) * r


def speed_angle(s):
    return 225 + 270 * s / 200.0


def font(sz):
    for p in ["C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/segoeui.ttf"]:
        if os.path.exists(p):
            return ImageFont.truetype(p, sz)
    return ImageFont.load_default()


def render(speed, valid, face_img):
    im = Image.new("RGB", (S, S), WHITE)
    d = ImageDraw.Draw(im)
    for s in range(0, 201, 5):
        major = s % 40 == 0
        ux, uy = (math.sin(math.radians(speed_angle(s))),
                  -math.cos(math.radians(speed_angle(s))))
        rin = 196 if major else 204
        x0, y0 = CX + ux * rin, CY + uy * rin
        x1, y1 = CX + ux * 214, CY + uy * 214
        c = tick_color(s)
        d.line([(x0, y0), (x1, y1)], fill=c, width=2 if major else 1)
    for s in (0, 40, 80, 120, 160, 200):
        lx, ly = point(speed_angle(s), 176)
        f = font(22)
        bb = d.textbbox((0, 0), str(s), font=f)
        d.text((lx - (bb[2]-bb[0])/2, ly - (bb[3]-bb[1])/2 - 2), str(s), fill=LABEL, font=f)

    # 中央插画：模拟固件 DRVF 解码——纯白像素跳过不写，底下刻度数字可透出。
    face_rgba = face_img.convert("RGBA")
    fp = face_rgba.load()
    for yy in range(FACE_SIZE):
        for xx in range(FACE_SIZE):
            r, g, b, _ = fp[xx, yy]
            if r == 255 and g == 255 and b == 255:
                fp[xx, yy] = (255, 255, 255, 0)
    im.paste(face_rgba, (CX - FACE_SIZE//2, CY - FACE_SIZE//2 + 10), face_rgba)

    # 指针
    ang = math.radians(speed_angle(speed if valid else 0))
    x0, y0 = CX + math.sin(ang)*150, CY - math.cos(ang)*150
    x1, y1 = CX + math.sin(ang)*212, CY - math.cos(ang)*212
    d.line([(x0, y0), (x1, y1)], fill=RED if (valid and speed > 100) else ORANGE, width=7)
    d.ellipse([x1-4, y1-4, x1+4, y1+4], fill=RED if (valid and speed > 100) else ORANGE)

    # 底部子仪表：数字 + km/h 水平垂直居中，无状态行
    scx, scy, sr = CX, CY + 182, 43
    d.ellipse([scx-sr, scy-sr, scx+sr, scy+sr], fill=WHITE, outline=EDGE, width=2)
    fnum = font(26)
    txt = str(speed) if valid else "--"
    bb = d.textbbox((0, 0), txt, font=fnum)
    num_h = bb[3] - bb[1]
    d.text((scx-(bb[2]-bb[0])/2, scy-11-num_h/2), txt, fill=LABEL, font=fnum)
    fu = font(14)
    bb = d.textbbox((0, 0), "km/h", font=fu)
    unit_h = bb[3] - bb[1]
    d.text((scx-(bb[2]-bb[0])/2, scy+12-unit_h/2), "km/h", fill=SUBTLE, font=fu)
    return im


def main():
    faces = [Image.open(os.path.join(SRC_DIR, f)).convert("RGB") for f in FACE_FILES]
    states = [(60, True, 0), (95, True, 1), (135, True, 2)]
    canvas = Image.new("RGB", (S*3, S), (240, 240, 240))
    for i, (spd, valid, fi) in enumerate(states):
        canvas.paste(render(spd, valid, faces[fi]), (i*S, 0))
    out = os.path.join(HERE, "driver_dial_preview.png")
    canvas.save(out)
    print("预览图:", out)


if __name__ == "__main__":
    main()
