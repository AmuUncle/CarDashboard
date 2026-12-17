#!/usr/bin/env python3
"""答案之书三态 UI 离线预览：主界面 / 翻页中 / 答案页，466 圆屏。"""
import os
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "answer_book_preview.png")

W = H = 466
CX, CY = W // 2, H // 2
BLACK = (0, 0, 0)
WHITE = (255, 255, 255)
GREY = (154, 154, 158)
TITLE = (225, 55, 72)
LINE = (68, 149, 160)
DOT_OFF = (66, 66, 72)

FONT_PATH = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools", "fonts",
                         "HarmonyOS_Sans_SC_Regular.ttf")
if not os.path.exists(FONT_PATH):
    FONT_PATH = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"


def font(px):
    return ImageFont.truetype(FONT_PATH, px)


def center_text(d, text, y, f, fill):
    bb = d.textbbox((0, 0), text, font=f)
    w = bb[2] - bb[0]
    d.text((CX - w / 2, y), text, font=f, fill=fill)


def make_intro():
    im = Image.new("RGB", (W, H), BLACK)
    d = ImageDraw.Draw(im)
    center_text(d, "答案之书", 150, font(38), TITLE)
    center_text(d, "心中默念问题", 220, font(22), WHITE)
    center_text(d, "轻触屏幕 · 翻开答案", 282, font(13), GREY)
    center_text(d, "或摇一摇", 312, font(13), GREY)
    for i in (-1, 0, 1):
        cx = CX + i * 16
        c = TITLE if i == 0 else DOT_OFF
        d.ellipse([cx - 3.2, 340 - 3.2, cx + 3.2, 340 + 3.2], fill=c)
    return im


def make_flip():
    im = Image.new("RGB", (W, H), BLACK)
    d = ImageDraw.Draw(im)
    phase = 0
    for i in range(3):
        cx = CX + (i - 1) * 22
        c = WHITE if i == phase else DOT_OFF
        d.ellipse([cx - 4, 210 - 4, cx + 4, 210 + 4], fill=c)
    center_text(d, "翻页中...", 246, font(21), WHITE)
    return im


def make_reveal(answer, page):
    im = Image.new("RGB", (W, H), BLACK)
    d = ImageDraw.Draw(im)
    center_text(d, "第 %d 页" % page, 146, font(18), TITLE)
    d.line([(CX - 96, 190), (CX + 96, 190)], fill=LINE, width=1)
    center_text(d, answer, 216, font(40), WHITE)
    d.line([(CX - 96, 280), (CX + 96, 280)], fill=LINE, width=1)
    center_text(d, "轻触回到主界面", 316, font(13), GREY)
    for i in (-1, 0, 1):
        cx = CX + i * 16
        c = TITLE if i == 1 else DOT_OFF
        d.ellipse([cx - 3, 346 - 3, cx + 3, 346 + 3], fill=c)
    return im


def main():
    frames = [make_intro(), make_flip(), make_reveal("顺其自然", 7)]
    gap = 24
    sheet = Image.new("RGB", (W * 3 + gap * 2, H), (28, 30, 36))
    for i, im in enumerate(frames):
        sheet.paste(im, (i * (W + gap), 0))
    sheet.save(OUT)
    print("预览图:", OUT)


if __name__ == "__main__":
    main()
