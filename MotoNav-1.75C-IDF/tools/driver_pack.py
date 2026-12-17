"""驾驶员表盘三态插画打包器 — 3 张 PNG → DRVF v1 RLE + C 数组（编进 app rodata）。

用途：把 res/driver/driver_calm/frown/shout.png（300×300 白底）压成
紧凑 RLE，生成 main/app/resources/driver_faces.cpp/.h/.bin。
白底与表盘底色一致（纯白），解码时"白色 run"直接跳过、只写非白像素，
因此无 alpha 通道、体积更小；边缘抗锯齿的近白像素按原色保留，过渡平滑。

资源随 app 一起 XIP，与 apps_icons/halo_plate/summer_tables 同一模式。

DRVF v1 格式（小端，全部 run 不跨行）：
  header 16B:
      magic    "DRVF"       4B
      version  u16 = 1      2B
      count    u16 = 3      2B
      size     u16 (边长)    2B
      reserved u16          2B
      reserved u32          4B
  index table: count × 8B:  { dataOff u32, dataLen u32 }
  per-face RLE（行优先，run 不跨行，len 1..128）:
      run header byte:
        bit7=0 → 白色/跳过 run，bits0-6 = len-1，无后续字节
        bit7=1 → 不透明 run，bits0-6 = len-1，后跟颜色 RGB565 小端 2B

用法（在 MotoNav-1.75C-IDF 目录下）:
  python tools/driver_pack.py
  python tools/driver_pack.py --verify     # 仅解码已生成 bin，输出预览图校验
"""
import argparse
import os
import struct
import sys

try:
    from PIL import Image
except ImportError:
    sys.exit("需要 Pillow：pip install Pillow")

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, os.pardir))
SRC_DIR = os.path.join(ROOT, "res", "driver")
OUT_CPP = os.path.join(ROOT, "main", "app", "resources", "driver_faces.cpp")
OUT_H = os.path.join(ROOT, "main", "app", "resources", "driver_faces.h")
OUT_BIN = os.path.join(ROOT, "main", "app", "resources", "driver_faces.bin")
PREVIEW = os.path.join(HERE, "preview", "driver_faces_decoded.png")

MAGIC = b"DRVF"
VERSION = 1
FACE_FILES = ["driver_calm.png", "driver_frown.png", "driver_shout.png"]
FACE_SIZE = 300
HEADER_BYTES = 16
INDEX_BYTES = 8
RLE_MAX = 128
ARRAY_NAME = "driverFacesBin"
WHITE = 0xFFFF          # RGB565 纯白 = 背景，跳过


def rgb565(r, g, b):
    return ((int(r) >> 3) << 11) | ((int(g) >> 2) << 5) | (int(b) >> 3)


def un565(c):
    r = ((c >> 11) & 0x1F) << 3
    g = ((c >> 5) & 0x3F) << 2
    b = (c & 0x1F) << 3
    return r, g, b


def is_white(c):
    return c == WHITE


def load_face(path):
    im = Image.open(path).convert("RGB")
    if im.size != (FACE_SIZE, FACE_SIZE):
        im = im.resize((FACE_SIZE, FACE_SIZE), Image.LANCZOS)
    return im


def encode_face(im):
    px = im.load()
    out = bytearray()
    white_runs = color_runs = 0
    for y in range(FACE_SIZE):
        x = 0
        while x < FACE_SIZE:
            c = rgb565(*px[x, y])
            if is_white(c):
                run = 1
                while (x + run < FACE_SIZE and run < RLE_MAX and
                       is_white(rgb565(*px[x + run, y]))):
                    run += 1
                out.append(run - 1)
                white_runs += 1
                x += run
            else:
                run = 1
                while (x + run < FACE_SIZE and run < RLE_MAX and
                       rgb565(*px[x + run, y]) == c):
                    run += 1
                out.append(0x80 | (run - 1))
                out.append(c & 0xFF)
                out.append((c >> 8) & 0xFF)
                color_runs += 1
                x += run
    return bytes(out), color_runs, white_runs


def decode_face(data, off, length):
    """按固件解码逻辑反向渲染，返回 RGB Image（离线校验）。白底跳过→填白。"""
    im = Image.new("RGB", (FACE_SIZE, FACE_SIZE), (255, 255, 255))
    px = im.load()
    x = y = 0
    p = off
    end = off + length
    while p < end and y < FACE_SIZE:
        hb = data[p]
        p += 1
        run = (hb & 0x7F) + 1
        if hb & 0x80:
            c = data[p] | (data[p + 1] << 8)
            p += 2
            rgb = un565(c)
            for _ in range(run):
                if x < FACE_SIZE:
                    px[x, y] = rgb
                x += 1
        else:
            x += run
        while x >= FACE_SIZE and y < FACE_SIZE:
            x -= FACE_SIZE
            y += 1
    return im


def pack():
    faces = []
    for name in FACE_FILES:
        path = os.path.join(SRC_DIR, name)
        if not os.path.exists(path):
            sys.exit("缺少源图：" + path)
        im = load_face(path)
        data, colored, white = encode_face(im)
        faces.append((name, data, im, colored, white))
        print(f"  {name}: {len(data):6d} B  color_runs={colored} white_runs={white}")

    data_off = HEADER_BYTES + len(FACE_FILES) * INDEX_BYTES
    index = []
    payload = bytearray()
    for _, d, _, _, _ in faces:
        index.append((data_off + len(payload), len(d)))
        payload.extend(d)

    bin_data = bytearray()
    bin_data += MAGIC
    bin_data += struct.pack("<HHHHI", VERSION, len(FACE_FILES), FACE_SIZE, 0, 0)
    assert len(bin_data) == HEADER_BYTES
    for off, ln in index:
        bin_data += struct.pack("<II", off, ln)
    bin_data += payload
    bin_data = bytes(bin_data)

    with open(OUT_BIN, "wb") as f:
        f.write(bin_data)
    emit_cpp(bin_data)
    emit_h()

    print(f"\nDRVF bin: {len(bin_data)} B ({len(bin_data)/1024:.1f} KiB)")
    print(f"  header {HEADER_BYTES}B + index {len(FACE_FILES)*INDEX_BYTES}B + payload {len(payload)}B")
    print("  (裸 RGB565 三张应为 %d B)" % (len(FACE_FILES) * FACE_SIZE * FACE_SIZE * 2))
    print(f"  写出 {OUT_BIN}")
    print(f"  写出 {OUT_CPP}")
    print(f"  写出 {OUT_H}")
    verify(bin_data)


def emit_cpp(bin_data):
    lines = [
        "// 自动生成，勿手改 —— 由 tools/driver_pack.py 从 res/driver 生成。",
        '#include "driver_faces.h"',
        "",
        f"const uint8_t {ARRAY_NAME}[] = {{",
    ]
    for i in range(0, len(bin_data), 16):
        chunk = bin_data[i:i + 16]
        lines.append("    " + ", ".join(f"0x{b:02X}" for b in chunk) + ",")
    lines.append("};")
    lines.append("")
    with open(OUT_CPP, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))


def emit_h():
    text = f"""// 自动生成，勿手改 —— 由 tools/driver_pack.py 生成。
#pragma once
#include <stdint.h>

// DRVF v1 header（小端）
#define DRVF_VERSION        {VERSION}
#define DRVF_FACE_COUNT     {len(FACE_FILES)}
#define DRVF_FACE_SIZE      {FACE_SIZE}
#define DRVF_HEADER_BYTES   {HEADER_BYTES}
#define DRVF_INDEX_BYTES    {INDEX_BYTES}

// 三态索引：0=calm(平静) 1=frown(皱眉) 2=shout(咬牙)
#define DRVF_CALM  0
#define DRVF_FROWN 1
#define DRVF_SHOUT 2

// 完整 bin：header + index table + 各 face RLE
extern const uint8_t {ARRAY_NAME}[];
"""
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write(text)


def verify(bin_data):
    count = struct.unpack_from("<H", bin_data, 6)[0]
    size = struct.unpack_from("<H", bin_data, 8)[0]
    assert bin_data[:4] == MAGIC and count == len(FACE_FILES) and size == FACE_SIZE
    imgs = []
    for i in range(count):
        off, length = struct.unpack_from("<II", bin_data, HEADER_BYTES + i * INDEX_BYTES)
        imgs.append(decode_face(bin_data, off, length))
    canvas = Image.new("RGB", (FACE_SIZE * count, FACE_SIZE), (255, 255, 255))
    for i, im in enumerate(imgs):
        canvas.paste(im, (i * FACE_SIZE, 0))
    os.makedirs(os.path.dirname(PREVIEW), exist_ok=True)
    canvas.save(PREVIEW)
    print(f"  预览图 {PREVIEW}")
    # 像素级比对：源图 vs 解码图，平均绝对差应极小（RGB565 量化误差）
    for (name, _, src, _, _), dec in zip(
            [(f, d, im, c, w) for f, d, im, c, w in
             [(FACE_FILES[i], None, load_face(os.path.join(SRC_DIR, FACE_FILES[i])), 0, 0)
              for i in range(count)]], imgs):
        a = src.load()
        b = dec.load()
        total = 0
        for yy in range(0, FACE_SIZE, 3):
            for xx in range(0, FACE_SIZE, 3):
                pa, pb = a[xx, yy], b[xx, yy]
                total += abs(pa[0] - pb[0]) + abs(pa[1] - pb[1]) + abs(pa[2] - pb[2])
        n = len(range(0, FACE_SIZE, 3)) ** 2 * 3
        print(f"  {name} 平均绝对差 = {total/n:.2f}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--verify", action="store_true", help="仅解码已有 bin 输出预览")
    args = ap.parse_args()
    if args.verify:
        if not os.path.exists(OUT_BIN):
            sys.exit("找不到 " + OUT_BIN)
        with open(OUT_BIN, "rb") as f:
            verify(f.read())
    else:
        pack()
