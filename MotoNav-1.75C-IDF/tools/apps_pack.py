"""应用中心图标打包器 — 9 张 PNG → APPI v1 裸 bin + C 数组（编进 app rodata）。

用途：把 res/apps/app (1..9).png 统一缩放到 64×64，保留 alpha，压成
紧凑 RLE，生成 main/app/resources/apps_icons.cpp/.h。资源随 app 一起
OTA，不占独立分区（与 halo_plate/summer_tables/cruise_bg 同一模式）。

APPI v1 格式（小端，全部 run 不跨行）：
  header 16B:
      magic    "APPI"         4B
      version  u16 = 1        2B
      count    u16            2B
      size     u16 (正方形边长) 2B
      reserved u16            2B
      reserved u32            4B
  index table: count × 8B:  { dataOff u32, dataLen u32 }
  per-icon RLE（按行优先，run 不跨行，len 1..128）:
      run header byte:
        bit7=0 → 透明 run，bits0-6 = len-1，无后续字节
        bit7=1 → 不透明 run，bits0-6 = len-1，后跟 3B:
                   colorLo u8, colorHi u8 (RGB565 小端), alpha u8 (17..255 量化 16 级)

解码端伪代码见 apps_icons.h；alpha 用 dogBlend 风格逐像素混合。
alpha <= ALPHA_CUT 视为全透明，直接跳过（复现 dog_pack v2 的柔和边缘策略）。

用法（在 MotoNav-1.75C-IDF 目录下）:
  python tools/apps_pack.py
  python tools/apps_pack.py --verify     # 仅解码已生成 bin，输出预览图校验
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
SRC_DIR = os.path.join(ROOT, "res", "apps")
OUT_CPP = os.path.join(ROOT, "main", "app", "resources", "apps_icons.cpp")
OUT_H = os.path.join(ROOT, "main", "app", "resources", "apps_icons.h")
OUT_BIN = os.path.join(ROOT, "main", "app", "resources", "apps_icons.bin")
PREVIEW = os.path.join(HERE, "preview", "apps_icons_decoded.png")

MAGIC = b"APPI"
VERSION = 1
ICON_COUNT = 9
ICON_SIZE = 64
ALPHA_CUT = 8
RLE_MAX = 128
HEADER_BYTES = 16
INDEX_BYTES = 8
ARRAY_NAME = "appsIconsBin"


def rgb565(r, g, b):
    return ((int(r) >> 3) << 11) | ((int(g) >> 2) << 5) | (int(b) >> 3)


def un565(c):
    r = ((c >> 11) & 0x1F) << 3
    g = ((c >> 5) & 0x3F) << 2
    b = (c & 0x1F) << 3
    return r, g, b


def qalpha(a):
    if a <= ALPHA_CUT:
        return 0
    q = ((int(a) + 8) // 17) * 17
    return max(17, min(255, q))


def load_icon(path):
    im = Image.open(path).convert("RGBA")
    # LANCZOS 在 RGBA 上正确缩放 alpha，避免先转 RGB 造成的黑边
    return im.resize((ICON_SIZE, ICON_SIZE), Image.LANCZOS)


def encode_icon(im):
    px = im.load()
    w = h = ICON_SIZE
    out = bytearray()
    opaque_runs = transparent_runs = 0
    for y in range(h):
        x = 0
        while x < w:
            r, g, b, a = px[x, y]
            if a <= ALPHA_CUT:
                run = 1
                while (x + run < w and px[x + run, y][3] <= ALPHA_CUT
                       and run < RLE_MAX):
                    run += 1
                out.append(run - 1)
                x += run
                transparent_runs += 1
            else:
                c = rgb565(r, g, b)
                aq = qalpha(a)
                run = 1
                while x + run < w and run < RLE_MAX:
                    rr, gg, bb, aa = px[x + run, y]
                    if aa <= ALPHA_CUT:
                        break
                    if rgb565(rr, gg, bb) != c or qalpha(aa) != aq:
                        break
                    run += 1
                out.append(0x80 | (run - 1))
                out.append(c & 0xFF)
                out.append((c >> 8) & 0xFF)
                out.append(aq)
                x += run
                opaque_runs += 1
    return bytes(out), opaque_runs, transparent_runs


def decode_icon(data, off, length):
    """按固件解码逻辑反向渲染，返回 RGBA Image（用于离线校验）。"""
    im = Image.new("RGBA", (ICON_SIZE, ICON_SIZE), (0, 0, 0, 0))
    px = im.load()
    x = y = 0
    p = off
    end = off + length
    while p < end and y < ICON_SIZE:
        hb = data[p]
        p += 1
        run = (hb & 0x7F) + 1
        if hb & 0x80:
            c = data[p] | (data[p + 1] << 8)
            a = data[p + 2]
            p += 3
            r, g, b = un565(c)
            for _ in range(run):
                if x < ICON_SIZE:
                    px[x, y] = (r, g, b, a)
                x += 1
        else:
            x += run
        while x >= ICON_SIZE and y < ICON_SIZE:
            x -= ICON_SIZE
            y += 1
    return im


def pack():
    icons = []
    for i in range(1, ICON_COUNT + 1):
        path = os.path.join(SRC_DIR, f"app ({i}).png")
        if not os.path.exists(path):
            sys.exit(f"缺少源图：{path}")
        im = load_icon(path)
        data, opaque, trans = encode_icon(im)
        icons.append((f"app ({i})", data, im, opaque, trans))
        print(f"  app ({i}): {len(data):6d} B  runs={opaque}/{trans}")

    data_off = HEADER_BYTES + ICON_COUNT * INDEX_BYTES
    index = []
    payload = bytearray()
    for _, d, _, _, _ in icons:
        index.append((data_off + len(payload), len(d)))
        payload.extend(d)

    bin_data = bytearray()
    bin_data += MAGIC
    bin_data += struct.pack("<HHHHI", VERSION, ICON_COUNT, ICON_SIZE, 0, 0)
    assert len(bin_data) == HEADER_BYTES
    for off, ln in index:
        bin_data += struct.pack("<II", off, ln)
    bin_data += payload
    bin_data = bytes(bin_data)

    with open(OUT_BIN, "wb") as f:
        f.write(bin_data)
    emit_cpp(bin_data)
    emit_h()

    print(f"\nAPPI bin: {len(bin_data)} B ({len(bin_data)/1024:.1f} KiB)")
    print(f"  header {HEADER_BYTES}B + index {ICON_COUNT*INDEX_BYTES}B + payload {len(payload)}B")
    print(f"  写出 {OUT_BIN}")
    print(f"  写出 {OUT_CPP}")
    print(f"  写出 {OUT_H}")
    verify(bin_data)


def emit_cpp(bin_data):
    lines = [
        "// 自动生成，勿手改 —— 由 tools/apps_pack.py 从 res/apps 生成。",
        '#include "apps_icons.h"',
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
    text = f"""// 自动生成，勿手改 —— 由 tools/apps_pack.py 生成。
#pragma once
#include <stdint.h>

// APPI v1 header（小端）
#define APPI_VERSION        1
#define APPI_ICON_COUNT     {ICON_COUNT}
#define APPI_ICON_SIZE      {ICON_SIZE}
#define APPI_HEADER_BYTES   {HEADER_BYTES}
#define APPI_INDEX_BYTES    {INDEX_BYTES}
#define APPI_ALPHA_CUT      {ALPHA_CUT}

// 完整 bin：header + index table + 各图标 RLE
extern const uint8_t {ARRAY_NAME}[];

// 解码辅助（用户在页面里直接内联即可，声明在此便于统一）：
//   const uint8_t *hdr = appsIconsBin;
//   count    = rd16(hdr + 6)   // = APPI_ICON_COUNT
//   size     = rd16(hdr + 8)   // = APPI_ICON_SIZE
//   iconOff  = rd32(hdr + 16 + i*8)
//   iconLen  = rd32(hdr + 16 + i*8 + 4)
//   run loop: hb=*p++; len=(hb&0x7f)+1;
//     if(hb&0x80) {{ c=p[0]|p[1]<<8; a=p[2]; p+=3;
//                   dogBlend(dst, c, a) 逐像素 }}
//     else        {{ dst += len }}   // 透明，跳过
//   run 不跨行：x 累计到 size 后换行。
"""
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write(text)


def verify(bin_data=None):
    if bin_data is None:
        with open(OUT_BIN, "rb") as f:
            bin_data = f.read()
    magic = bin_data[:4]
    version, count, size = struct.unpack("<HHH", bin_data[4:10])
    if magic != MAGIC or version != VERSION or count != ICON_COUNT or size != ICON_SIZE:
        sys.exit(f"bin 头校验失败: magic={magic} ver={version} count={count} size={size}")

    cell = ICON_SIZE + 8
    cols = 3
    rows = (ICON_COUNT + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cell, rows * (cell + 14)), (240, 240, 240))
    from PIL import ImageDraw
    d = ImageDraw.Draw(sheet)

    for i in range(count):
        off, ln = struct.unpack("<II", bin_data[HEADER_BYTES + i * INDEX_BYTES:
                                                HEADER_BYTES + (i + 1) * INDEX_BYTES])
        decoded = decode_icon(bin_data, off, ln)
        # alpha 混合到白底展示（模拟浅色背景），另存透明版供逐像素核对
        bg = Image.new("RGBA", (ICON_SIZE, ICON_SIZE), (255, 255, 255, 255))
        bg.alpha_composite(decoded)
        x = (i % cols) * cell + 4
        y = (i // cols) * (cell + 14) + 4
        sheet.paste(bg.convert("RGB"), (x, y))
        d.text((x, y + ICON_SIZE + 1), f"app ({i+1}) {ln}B", fill=(0, 0, 0))

    os.makedirs(os.path.dirname(PREVIEW), exist_ok=True)
    sheet.save(PREVIEW)
    print(f"  校验预览 {PREVIEW}")
    return sheet


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--verify", action="store_true", help="仅解码校验已生成 bin")
    args = ap.parse_args()
    if args.verify:
        verify()
    else:
        pack()


if __name__ == "__main__":
    main()
