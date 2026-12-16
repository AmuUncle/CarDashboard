"""小财犬 TABLE 资源打包器 — 9 组 sprite → DOG2 裸 bin（PLAN-086 / T-136）。

格式（小端）：
  header 16B: "DOG2" | version u16=2 | groupCount u16 | canvasW u16 | canvasH u16 | reserved u32
  group table: groupCount × 24B:
      id u8 | reserved u8 | count u16 | w u16 | h u16
      paletteOff u32 | offsetsOff u32 | rleOff u32 | rleBytes u32
  data per group: palette 512B(uint16×256 RGB565, slot0=透明)
                  + (count+1)×u32 offsets + RLE
  RLE 变长 run：
      透明   [len-1 (1B)][0 (1B)]                    共 2B
      不透明 [len-1 (1B)][colorIdx (1B)][alpha (1B)] 共 3B
      len 1..128；alpha 量化 16 级（17..255）；按行优先整幅画布。

版本 2（2026-12-16 alpha 支持）：
  * v1 把 alpha>8 一律实画、丢弃 alpha → 所有叠加层半透明边缘变硬黑边。
  * v2 调色板仍 uint16（256 槽，不存 alpha），alpha 改放 RLE run 第 3 字节，
    解码端 dogBlend(dst, src, alpha) 逐像素混合，复现 Qt drawPixmap 的柔和边缘。
  * 透明 run 保持 2B（省体积），不透明 run 3B。
  * G_BACK 改为 PC 端三合一离线合成：img_0001 ⊕ 财神静态 ⊕ img_0005，
    三者都是死图、坐标固定，PC 端 alpha_composite 正确混合 → 满幅不透明底图，
    财神/表壳黑边一并消失，运行时也不再 decode 这两层。

用法（在 MotoNav-1.75C-IDF 目录下）:
  python tools/dog_pack.py
"""
import argparse
import math
import os
import struct
import sys

try:
    from PIL import Image, ImageChops, ImageStat
except ImportError:
    sys.exit("需要 Pillow：pip install Pillow")

DEFAULT_SRC = r"C:/Users/hudejie/Downloads/解包资源/解包资源/小财犬/images"
HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_BIN = os.path.join(HERE, os.pardir, "main", "app", "resources", "dog_pack.bin")

ALPHA_CUT = 8
RLE_MAX = 128
VERSION = 2
HEADER_BYTES = 16
GROUP_BYTES = 24
PALETTE_BYTES = 256 * 2          # uint16 × 256
PARTITION_LIMIT = 0x80000        # dogres 512 KiB，硬上限

# (id, 名称, 文件名 pattern 或单文件, 张数)  —— id 顺序即固件 GroupId 枚举
# 表壳/财神已三合一进 G_BACK，不再单独成组（v2 变长 RLE 下每组合计 ~204KiB 死数据，
# 会撑爆 512KiB 分区）。回退靠素材 + 本脚本重新生成 v1，不在 bin 里常驻。
GROUPS = [
    (0, "背景三合一", "img_0001.png", 1),            # load_group gid=0 特殊：BG⊕财神⊕CASE
    (1, "祝福语",     "img_arr_0005_%02d.png", 6),
    (2, "天气文字",   "img_arr_0002_%02d.png", 18),
    (3, "数字",       "img_arr_0001_%02d.png", 10),
    (4, "星期",       "img_arr_0004_%02d.png", 7),
    (5, "符号",       "img_arr_0003_%02d.png", 11),
    (6, "时间数字",   "img_arr_0006_%02d.png", 10),
]

# 财神在 Qt widget.cpp:73 / 固件 DialDog 的绘制坐标
CX = CY = 233
GOD_DX = CX - 388 // 2       # 39
GOD_DY = CY - 331 // 2 + 50  # 118


def rgb565(r, g, b):
    return ((int(r) >> 3) << 11) | ((int(g) >> 2) << 5) | (int(b) >> 3)


def qalpha(a):
    """alpha 量化到 16 级（17..255）；<=ALPHA_CUT 返回 0（透明）。"""
    if a <= ALPHA_CUT:
        return 0
    q = ((int(a) + 8) // 17) * 17
    return max(17, min(255, q))


def rle_encode(flat):
    """flat: list of (colorIdx, alphaQ)。透明 idx=0 → 2B，不透明 → 3B。"""
    out = bytearray()
    n = len(flat)
    i = 0
    while i < n:
        idx, a = flat[i]
        key = (idx, a if idx else 0)
        j = i + 1
        lim = min(i + RLE_MAX, n)
        while j < lim and (flat[j][0], flat[j][1] if flat[j][0] else 0) == key:
            j += 1
        out.append(j - i - 1)      # len-1
        out.append(idx)
        if idx:
            out.append(a)
        i = j
    return bytes(out)


def fit_to(base, im):
    if im.size == base.size:
        return im
    return im.resize(base.size, Image.LANCZOS)


def paste_on(base, im, dx, dy):
    """把 im 贴到 base 尺寸的透明画布 (dx,dy)，供 alpha_composite。"""
    layer = Image.new("RGBA", base.size, (0, 0, 0, 0))
    layer.alpha_composite(im, (dx, dy))
    return layer


def load_group(src, gid, pattern, count):
    """gid=0 特殊处理：img_0001 ⊕ 财神静态 ⊕ img_0005 三合一离线合成。"""
    if gid == 0:
        bg_path = os.path.join(src, "img_0001.png")
        case_path = os.path.join(src, "img_0005.png")
        god_path = os.path.join(src, "img_arr_0000_00.png")
        for p in (bg_path, case_path, god_path):
            if not os.path.isfile(p):
                sys.exit("缺少素材: %s" % p)
        bg = Image.open(bg_path).convert("RGBA")
        god = Image.open(god_path).convert("RGBA")
        case = Image.open(case_path).convert("RGBA")
        comp = Image.alpha_composite(bg, paste_on(bg, god, GOD_DX, GOD_DY))
        comp = Image.alpha_composite(comp, fit_to(bg, case))
        print("G_BACK 三合一: img_0001 ⊕ 财神(%d,%d) ⊕ img_0005 = %s"
              % (GOD_DX, GOD_DY, comp.size))
        return [comp]
    files = []
    if "%02d" in pattern:
        files = [os.path.join(src, pattern % i) for i in range(count)]
    else:
        files = [os.path.join(src, pattern)]
    ims = []
    for f in files:
        if not os.path.isfile(f):
            sys.exit("缺少素材: %s" % f)
        ims.append(Image.open(f).convert("RGBA"))
    return ims


def pack_group(gid, name, ims):
    """返回 dict: w,h,palette(list u16),offsets(list u32),rle(bytes),psnr。"""
    W = max(im.width for im in ims)
    H = max(im.height for im in ims)

    # 联合量化：只取 alpha>cut 的像素做 RGB median cut；alpha 不参与颜色量化。
    opaque_rows = []
    for im in ims:
        rgb = im.convert("RGB")
        al = list(im.getchannel("A").getdata())
        px = list(rgb.getdata())
        opaque_rows.extend(px[i] for i, v in enumerate(al) if v > ALPHA_CUT)
    if not opaque_rows:
        sys.exit("组 %d %s 无有效不透明像素" % (gid, name))
    big = Image.new("RGB", (len(opaque_rows), 1))
    big.putdata(opaque_rows)
    q = big.quantize(colors=255, method=Image.MEDIANCUT)
    pal = q.getpalette() or []
    pal = (pal + [0] * (255 * 3))[:255 * 3]

    recon = q.convert("RGB")
    stat = ImageStat.Stat(ImageChops.difference(big, recon))
    mse = sum(v * v for v in stat.rms) / 3.0
    psnr = 99.0 if mse == 0 else 10.0 * math.log10(255.0 * 255.0 / mse)

    # 调色板 uint16 RGB565；槽0=透明(0)，颜色占 1..255
    pal16 = [0]
    for i in range(255):
        pal16.append(rgb565(pal[i * 3], pal[i * 3 + 1], pal[i * 3 + 2]))

    offsets = [0]
    blobs = []
    for im in ims:
        iw, ih = im.size
        idx_list = list(im.convert("RGB").quantize(palette=q, dither=Image.NONE).getdata())
        al = list(im.getchannel("A").getdata())
        flat = []
        for row in range(H):
            for col in range(W):
                if row < ih and col < iw:
                    k = row * iw + col
                    a = qalpha(al[k])
                    if a == 0:
                        flat.append((0, 0))
                    else:
                        flat.append((idx_list[k] + 1, a))
                else:
                    flat.append((0, 0))
        blob = rle_encode(flat)
        blobs.append(blob)
        offsets.append(offsets[-1] + len(blob))
    rle = b"".join(blobs)
    return dict(id=gid, name=name, count=len(ims), w=W, h=H,
                palette=pal16[:256], offsets=offsets, rle=rle, psnr=psnr)


def build(src, bin_path):
    groups = []
    for gid, name, pattern, count in GROUPS:
        ims = load_group(src, gid, pattern, count)
        groups.append(pack_group(gid, name, ims))

    table_off = HEADER_BYTES
    data_off = table_off + GROUP_BYTES * len(groups)
    cursors = []
    cur = data_off
    for g in groups:
        p_off = cur
        o_off = p_off + PALETTE_BYTES
        r_off = o_off + (g["count"] + 1) * 4
        cursors.append((p_off, o_off, r_off))
        cur = r_off + len(g["rle"])

    out = bytearray()
    out += struct.pack("<4sHHHHI", b"DOG2", VERSION, len(groups),
                       max(g["w"] for g in groups), max(g["h"] for g in groups), 0)
    for g, (p_off, o_off, r_off) in zip(groups, cursors):
        out += struct.pack("<BBHHHIIII", g["id"], 0, g["count"], g["w"], g["h"],
                           p_off, o_off, r_off, len(g["rle"]))
    for g, (p_off, o_off, r_off) in zip(groups, cursors):
        out += struct.pack("<256H", *g["palette"])
        out += struct.pack("<%dI" % (g["count"] + 1), *g["offsets"])
        out += g["rle"]

    total = len(out)
    print("=" * 72)
    print("%-12s %4s %10s %10s %8s" % ("组", "张数", "画布", "RLE", "PSNR"))
    for g in groups:
        print("%-12s %4d %4dx%-4d %8d B %7.1f dB"
              % (g["name"], g["count"], g["w"], g["h"], len(g["rle"]), g["psnr"]))
    print("-" * 72)
    print("版本 %d / 组表 %d B / 数据起点 %d B" % (VERSION, GROUP_BYTES * len(groups), data_off))
    print("bin 总长 %d B = %.1f KiB / 分区上限 %d B = %.0f KiB"
          % (total, total / 1024.0, PARTITION_LIMIT, PARTITION_LIMIT / 1024.0))
    if total > PARTITION_LIMIT:
        sys.exit("!! 超过 dogres 分区上限，需重新评估尺寸/色数")
    os.makedirs(os.path.dirname(os.path.abspath(bin_path)), exist_ok=True)
    with open(bin_path, "wb") as f:
        f.write(out)
    print("输出: %s" % bin_path)
    return groups, out


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=DEFAULT_SRC)
    ap.add_argument("--bin", default=DEFAULT_BIN)
    args = ap.parse_args()
    build(args.src, args.bin)
