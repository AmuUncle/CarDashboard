"""小财犬逐帧动画生成器 — 24 张 PNG → 256 色调色板 + RLE 索引（PLAN-020 / PLAN-024）。

原理
----
原素材是华为表盘工程里的 RGBA 388×331 × 24 帧。做三件事压到 ~1.38 MiB：

  1. 裁切：合并 24 帧的 alpha 包围盒，388×331 → 373×324（去掉四周透明边）
  2. alpha 预乘黑底：rgb' = rgb × alpha/255 —— 半透明边缘自然过渡到黑，
     解码时无需透明判断，整块矩形不透明直贴（页面本身是黑底，视觉无差别）
  3. 256 色联合 median cut + RLE：24 帧像素拼一起量化一次保证跨帧调色板一致，
     再按 [count-1][index] 做游程编码（全图连续，跨行合并 run）

**存放位置（PLAN-024 / T-024 起）**：不再编进 app 的 `.rodata`，而是烧到独立
data 分区 `dogres`，运行时用 `esp_partition_read` 按帧读。原因是链接脚本里
`.ext_ram.dummy` = flash text+rodata 体积，那段虚拟地址与 PSRAM heap 共用同一
窗口（memory.ld: extern_ram_seg 与 drom0_0_seg 同址），rodata 每 1 MB 就吃掉
1 MB 可用 PSRAM。1.38 MB 狗帧曾把可用 PSRAM 从约 2.85 MB 压到 1.47 MB，直接
导致导航栅格双缓冲分配失败。

bin 格式（小端，头部 16 B）：
  off 0   "DOG1"        4 B  magic
  off 4   W u16         2 B
  off 6   H u16         2 B
  off 8   frames u8     1 B
  off 9   fps u8        1 B
  off 10  reserved      2 B
  off 12  maxFrameLen u32  4 B   最大单帧 RLE 字节数（板端帧缓冲尺寸）
  off 16  palette       512 B   RGB565 × 256
  off 528 offs          (frames+1) × u32   帧偏移，末项 = 总长
  off ..  rle           N B

用法（在 MotoNav-1.75C-IDF 目录下）:
  python tools/dog_frames.py --bin main/app/resources/dog_frames.bin   # 烧分区用（当前）
  python tools/dog_frames.py --scale 0.50 --bin main/app/resources/dog_frames.bin # 当前表盘尺寸
  python tools/dog_frames.py                                           # 回退：生成 .h/.cpp 编进 app
  python tools/dog_frames.py --colors 128                              # 更小、有轻微色带
  python tools/dog_frames.py --src <图片目录>                           # 覆盖素材路径
"""
import argparse
import glob
import os
import struct
import sys

import numpy as np
from PIL import Image

# 默认素材目录（解包资源，含 img_arr_0000_00..23.png）
DEFAULT_SRC = r"C:/Users/hudejie/Downloads/解包资源/解包资源/小财犬/images"
# 默认输出目录（相对本脚本所在工程根）
HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUT = os.path.join(HERE, os.pardir, "main", "app", "resources")
# alpha 阈值：低于此值视为完全透明（预乘后即为黑）
ALPHA_CUT = 8
# RLE 单 run 上限（1 字节 count-1，最大 128）
RLE_MAX = 128


def rgb565(r, g, b):
    """24 位 RGB → 16 位 RGB565（与板端 framebuffer 一致）。"""
    return ((int(r) >> 3) << 11) | ((int(g) >> 2) << 5) | (int(b) >> 3)


def load_and_flatten(src_dir, scale=1.0):
    """读全部帧，返回 (frames_rgb_uint8[H,W,3], (W,H), bbox)。"""
    files = sorted(glob.glob(os.path.join(src_dir, "img_arr_0000_*.png")))
    if not files:
        sys.exit("未找到 img_arr_0000_*.png，检查 --src 路径: %s" % src_dir)
    arrs = [np.array(Image.open(f).convert("RGBA")) for f in files]
    h0, w0 = arrs[0].shape[:2]
    for i, a in enumerate(arrs):
        if a.shape[:2] != (h0, w0):
            sys.exit("第 %d 帧尺寸 %s 与首帧 %s 不一致" % (i, a.shape[:2], (h0, w0)))

    # 合并所有帧的非透明包围盒（单帧 bbox 会切掉别的帧才用到的区域）
    mask = np.zeros((h0, w0), bool)
    for a in arrs:
        mask |= (a[:, :, 3] > ALPHA_CUT)
    ys, xs = np.nonzero(mask)
    x0, x1, y0, y1 = xs.min(), xs.max(), ys.min(), ys.max()
    w, h = x1 - x0 + 1, y1 - y0 + 1

    # alpha 预乘黑底 + 裁切
    out = []
    for a in arrs:
        af = a[:, :, 3:4].astype(np.float32) / 255.0
        rgb = np.rint(a[:, :, :3].astype(np.float32) * af).clip(0, 255).astype(np.uint8)
        out.append(rgb[y0:y1 + 1, x0:x1 + 1])
    if scale < 0.999:
        out_w = max(1, int(round(w * scale)))
        out_h = max(1, int(round(h * scale)))
        out = [np.array(Image.fromarray(rgb, "RGB").resize(
                    (out_w, out_h), Image.Resampling.LANCZOS), dtype=np.uint8)
               for rgb in out]
        w, h = out_w, out_h
    return out, (w, h), (x0, y0)


def build_palette(frames_rgb, colors):
    """24 帧像素合并做一次 median cut，返回 (P 模式模板 q, pal[N,3])。"""
    allpix = np.concatenate([f.reshape(-1, 3) for f in frames_rgb], axis=0)
    # 拼成 1 像素高的大图交给 Pillow 量化（内存约 3×2.9M 字节，可接受）
    big = Image.fromarray(allpix.reshape(-1, 1, 3), "RGB")
    q = big.quantize(colors=colors, method=Image.MEDIANCUT)
    pal = np.array(q.getpalette()[:colors * 3], dtype=np.uint8).reshape(-1, 3)
    if len(pal) < 256:  # 补齐 256 槽，避免板端越界
        pal = np.vstack([pal, np.zeros((256 - len(pal), 3), np.uint8)])
    return q, pal


def quantize_frames(frames_rgb, q):
    """用同一张调色板逐帧量化，dither=NONE 保证可重复（抖动会引入噪点且伤 RLE）。"""
    return [np.array(Image.fromarray(f, "RGB").quantize(palette=q, dither=Image.NONE),
                     dtype=np.uint8) for f in frames_rgb]


def rle_encode(flat):
    """游程编码：[count-1 (1B)][index (1B)]，count 1..128。"""
    out = bytearray()
    n = len(flat)
    i = 0
    while i < n:
        v = int(flat[i])
        j = i + 1
        lim = min(i + RLE_MAX, n)
        while j < lim and int(flat[j]) == v:
            j += 1
        out.append(j - i - 1)
        out.append(v)
        i = j
    return bytes(out)


def write_c_array(fh, name, ctype, data, per_line=24):
    """写 C 数组，十进制逗号分隔，每行 per_line 个。"""
    fh.write("const %s %s[] = {\n" % (ctype, name))
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        fh.write("  " + ", ".join(str(int(x)) for x in chunk) + ",\n")
    fh.write("};\n\n")


def write_bin(path, w, h, frames, fps, pal565, offs, rle):
    """写裸 bin（烧到 dogres 分区）。格式见文件头注释。"""
    max_frame = max(offs[i + 1] - offs[i] for i in range(frames))
    head = struct.pack("<4sHHBBHI", b"DOG1", w, h, frames, fps, 0, max_frame)
    body = bytearray(head)
    body += struct.pack("<256H", *pal565)                    # 512 B 调色板
    body += struct.pack("<%dI" % (frames + 1), *offs)        # 偏移表
    body += rle
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(body)
    return max_frame, len(body)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=DEFAULT_SRC, help="PNG 帧目录")
    ap.add_argument("--out-dir", default=DEFAULT_OUT, help="输出目录")
    ap.add_argument("--colors", type=int, default=256, help="调色板色数（<=256）")
    ap.add_argument("--fps", type=int, default=12, help="播放帧率（写进宏，供页面用）")
    ap.add_argument("--scale", type=float, default=1.0,
                    help="alpha 预乘后缩放比例（0 < scale <= 1；默认原尺寸）")
    ap.add_argument("--bin", default=None,
                    help="输出裸 bin（烧到 dogres 分区）；给了此项就不再生成 .h/.cpp")
    args = ap.parse_args()
    if not (2 <= args.colors <= 256):
        sys.exit("--colors 必须在 2..256")
    if not (0.0 < args.scale <= 1.0):
        sys.exit("--scale 必须在 (0, 1] 范围")

    frames_rgb, (w, h), (ox, oy) = load_and_flatten(args.src, args.scale)
    q, pal = build_palette(frames_rgb, args.colors)
    idxs = quantize_frames(frames_rgb, q)

    # RLE + 偏移表
    blobs = [rle_encode(idx.flatten()) for idx in idxs]
    offs = [0]
    for b in blobs:
        offs.append(offs[-1] + len(b))
    total = offs[-1]

    # 自校验：解码回 RGB，算 PSNR（<=40 dB 说明量化过粗，需要调 --colors）
    mse_sum = 0.0
    cnt = 0
    for src, idx in zip(frames_rgb, idxs):
        dec = pal[idx].astype(np.float32)
        d = dec - src.astype(np.float32)
        mse_sum += float((d * d).sum())
        cnt += d.size
    mse = mse_sum / max(cnt, 1)
    psnr = 10.0 * np.log10(255.0 * 255.0 / mse) if mse > 0 else 99.0

    # 调色板转 RGB565
    pal565 = [rgb565(p[0], p[1], p[2]) for p in pal]
    allrle = b"".join(blobs)

    outs = []
    if args.bin:
        max_frame, bin_len = write_bin(args.bin, w, h, len(frames_rgb), args.fps,
                                       pal565, offs, allrle)
        outs.append(args.bin)
    else:
        os.makedirs(args.out_dir, exist_ok=True)
        head = ("// 由 tools/dog_frames.py 从 解包资源/小财犬 生成 — 手改无效，重跑脚本会覆盖。\n"
                "// 素材 %d 帧 RGBA，裁切为 %dx%d（原图偏移 %d,%d），alpha 预乘黑底，%d 色调色板 + RLE。\n"
                % (len(frames_rgb), w, h, ox, oy, args.colors))

        hp = os.path.join(args.out_dir, "dog_frames.h")
        with open(hp, "w", encoding="utf-8", newline="\n") as f:
            f.write(head)
            f.write("#pragma once\n#include <stdint.h>\n\n")
            f.write("#define DOG_W %d\n#define DOG_H %d\n" % (w, h))
            f.write("#define DOG_FRAMES %d\n#define DOG_FPS %d\n\n" % (len(frames_rgb), args.fps))
            f.write("extern const uint16_t dog_pal[256];   // RGB565 调色板（未用槽为 0）\n")
            f.write("extern const uint8_t  dog_rle[];      // 全部帧 RLE 串联\n")
            f.write("extern const uint32_t dog_offs[%d];   // 第 i 帧起始偏移，末项=总长\n" % (len(frames_rgb) + 1))

        cp = os.path.join(args.out_dir, "dog_frames.cpp")
        with open(cp, "w", encoding="utf-8", newline="\n") as f:
            f.write(head)
            f.write('#include "dog_frames.h"\n\n')
            write_c_array(f, "dog_pal", "uint16_t", pal565, 16)
            write_c_array(f, "dog_rle", "uint8_t", allrle, 24)
            write_c_array(f, "dog_offs", "uint32_t", offs, 12)
        outs += [hp, cp]

    print("帧数        : %d" % len(frames_rgb))
    print("裁切尺寸    : %dx%d (原 %d,%d 起)" % (w, h, ox, oy))
    print("调色板      : %d 色 (RGB565 %d B)" % (args.colors, 512))
    print("RLE 总字节  : %d = %.3f MiB" % (total, total / 1048576.0))
    print("解码缓冲    : %d B = %.0f KiB" % (w * h * 2, w * h * 2 / 1024.0))
    if args.bin:
        print("单帧最大    : %d B（板端帧缓冲需 ≥ 此值）" % max_frame)
        print("bin 总长    : %d B = %.3f MiB" % (bin_len, bin_len / 1048576.0))
    print("量化质量    : MSE=%.3f  PSNR=%.2f dB %s"
          % (mse, psnr, "(视觉无损)" if psnr >= 38 else "(偏低，考虑提高 --colors)"))
    for p in outs:
        print("输出        : %s" % p)


if __name__ == "__main__":
    main()
