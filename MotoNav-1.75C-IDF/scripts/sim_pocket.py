"""离线模拟渲染 DialPocket 三款表盘几何（不编译固件），用于检查数字/刻度/副盘是否重叠或被圆边裁切。"""
import math
from PIL import Image, ImageDraw, ImageFont

S = 466
CX = CY = 233
FONT = "C:/Windows/Fonts/arialbd.ttf"


def c565(v):
    return (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)


def polar(cx, cy, deg, r):
    a = math.radians(deg - 90)
    return cx + math.cos(a) * r, cy + math.sin(a) * r


def font(px):
    try:
        return ImageFont.truetype(FONT, px)
    except Exception:
        return ImageFont.load_default()


def draw_face(st):
    im = Image.new("RGB", (S, S), c565(st["dial"]))
    d = ImageDraw.Draw(im)
    if st["bezel"]:
        d.ellipse([CX - 229, CY - 229, CX + 229, CY + 229], outline=c565(0xCE9A), width=1)

    r_out = 185.0 if st["minutes"] else 208.0
    for i in range(60):
        if i in (0, 1, 59):
            continue
        five = i % 5 == 0
        if st["minutes"]:
            r_in = r_out - (12 if five else 8)
        else:
            r_in = r_out - (20 if five else 9)
        x0, y0 = polar(CX, CY, i * 6, r_in)
        x1, y1 = polar(CX, CY, i * 6, r_out)
        col = st["accent"] if st["minutes"] else st["ink"]
        d.line([x0, y0, x1, y1], fill=c565(col), width=(3 if five else 1) if st["minutes"] else (4 if five else 1))

    if st["minutes"]:
        mins = ["60", "5", "10", "15", "20", "25", "30", "35", "40", "45", "50", "55"]
        f = font(9)
        for i, t in enumerate(mins):
            x, y = polar(CX, CY, i * 30, 233 - 31)
            d.text((x, y), t, font=f, fill=c565(st["accent"]), anchor="mm")

    f = font(8 * st["size"])
    for i, t in enumerate(st["nums"]):
        x, y = polar(CX, CY, i * 30, 233 - st["inset"])
        d.text((x, y), t, font=f, fill=c565(st["ink"]), anchor="mm")

    sub_r, sub_cy = 46, CY + 88
    if st["sub"]:
        d.ellipse([CX - sub_r - 2, sub_cy - sub_r - 2, CX + sub_r + 2, sub_cy + sub_r + 2], fill=c565(st["bezelEdge"]))
        d.ellipse([CX - sub_r, sub_cy - sub_r, CX + sub_r, sub_cy + sub_r], fill=c565(st["subC"]))
        for i in range(12):
            x0, y0 = polar(CX, sub_cy, i * 30, sub_r - 9)
            x1, y1 = polar(CX, sub_cy, i * 30, sub_r - 3)
            d.line([x0, y0, x1, y1], fill=c565(st["ink"]), width=1)

    # 时分针（10:10:30 便于看重叠）
    for deg, ln, w in ((305, 233 * st["hLen"], st["hW"]), (60, 233 * st["mLen"], st["mW"])):
        x, y = polar(CX, CY, deg, ln)
        d.line([CX, CY, x, y], fill=c565(st["hand"]), width=int(w))

    if st["sub"]:
        x0, y0 = polar(CX, sub_cy, 180, -6)
        x1, y1 = polar(CX, sub_cy, 180, sub_r - 6)
        d.line([x0, y0, x1, y1], fill=c565(st["accent"]), width=2)
        d.ellipse([CX - 9, CY - 9, CX + 9, CY + 9], fill=c565(st["accent"]))
        d.ellipse([CX - 7, CY - 7, CX + 7, CY + 7], fill=c565(st["hand"]))
    else:
        x, y = polar(CX, CY, 180, 233 * st["sLen"])
        d.line([CX, CY, x, y], fill=c565(st["sec"]), width=2)
        d.ellipse([CX - 9, CY - 9, CX + 9, CY + 9], fill=c565(st["hand"]))
        d.ellipse([CX - 5, CY - 5, CX + 5, CY + 5], fill=c565(st["sec"]))
    return im


ROMAN = ["XII", "I", "II", "III", "IIII", "V", "VI", "VII", "VIII", "IX", "X", "XI"]
ARABIC = ["12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"]

faces = {
    "roman": dict(nums=ROMAN, size=3, inset=72, sub=True, minutes=False, bezel=False,
                  dial=0xF75A, subC=0xEEF8, ink=0x2902, accent=0x9943, bezelEdge=0x7AC4,
                  hand=0x2902, sec=0xC145, hLen=.52, mLen=.80, sLen=0, hW=12, mW=8),
    "arabic": dict(nums=ARABIC, size=4, inset=74, sub=False, minutes=False, bezel=False,
                   dial=0xF75A, subC=0xEEF8, ink=0x2902, accent=0x9943, bezelEdge=0x7AC4,
                   hand=0x2902, sec=0xC145, hLen=.52, mLen=.80, sLen=.86, hW=12, mW=8),
    "black": dict(nums=ARABIC, size=5, inset=92, sub=False, minutes=True, bezel=True,
                  dial=0x0020, subC=0x1082, ink=0xF77B, accent=0x9CD3, bezelEdge=0x7C31,
                  hand=0xDEFC, sec=0xDEFC, hLen=.48, mLen=.74, sLen=.82, hW=6, mW=4),
}

for name, st in faces.items():
    draw_face(st).save(f"pocket_{name}.png")
print("rendered", ", ".join(faces))
