"""中文点阵字体生成器 — 移植自 HaloWatch-IDF tools/halo_assets.py，只保留字体（font）路径。

原理：PC 端用 Pillow/FreeType 把 TTF 按目标字号一次性渲染成 4bit 抗锯齿掩码，
打包为 C 数组；板端只做「UTF-8 解码 + 二分查表 + 掩码混合」，零字体解析开销。
（不在板上解析曲线/实时光栅化——每帧都做太贵，预渲染一次终身受益。）

用法（在 MotoNav-1.75C-IDF 目录下）:
  python tools/cn_assets.py
读取 tools/cn.conf（一行一个字体资源），写:
  main/app/resources/cn_assets.h   — extern 声明（include src/core/CnText.h 取结构定义）
  main/app/resources/cn_assets.cpp — C 数组（约 1.66MB，编译进 app0 分区）
预览: tools/preview/font_<名称>.png（全部字形一字排开，人工核验用）

cn.conf 格式（# 为注释；字体名相对 tools/fonts）:
  font  名称  字体.ttf  字号px  字集…
字集写法:
  digits latin punct      内置 ASCII 集
  cn3500                  tools/3500+symbols.txt 全量（3517 汉字 + ASCII + 中文标点）
  "任意字符串"            直接给字符
  0x4E2D                  单个码点
产物结构（与 src/core/CnText.h 的 CnMask/CnFont 一一对应）:
  掩码 4bit/像素，每行 (w+1)/2 字节、左像素在高 4bit；ext 每行记录首/末非空列（绘制跳过空白）。
  codes 升序 → 板端二分查找。纯字节流，无字节序问题（本项目 framebuffer 为标准小端 RGB565）。
"""
import os
import re
import shlex
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))  # MotoNav-1.75C-IDF/
FONTS = os.path.join(ROOT, "tools", "fonts")
OUT_DIR = os.path.join(ROOT, "main", "app", "resources")
PREVIEW = os.path.join(ROOT, "tools", "preview")

# 内置字符集；cn3500 从 tools/3500+symbols.txt 全量读入（见 PLAN-013 §2.2）
SETS = {
    "digits": "0123456789",
    "latin": "".join(chr(c) for c in range(0x20, 0x7F)),
    "punct": " .,:;!?-–—+−%°«»…·/()",
}


def _load_cn_symbols():
    """中文字集：直接读 tools/3500+symbols.txt（UTF-8）。
    含 3517 个汉字 + 95 个 ASCII + 中文标点/符号（、。《》【】℃·—…等）。
    do_font 按码点去重；字体缺字形的字符会跳过并打印提示。"""
    path = os.path.join(ROOT, "tools", "3500+symbols.txt")
    with open(path, encoding="utf-8") as f:
        s = f.read()
    return s.replace("\n", "").replace("\r", "").replace("\t", "")


SETS["cn3500"] = _load_cn_symbols()


def q4(a):
    """0..255 灰度 → 0..15（四舍五入），即 4bit 掩码值。"""
    return np.clip((a.astype(np.int32) * 15 + 127) // 255, 0, 15).astype(np.uint8)


def pack4(a4):
    """4bit 掩码打包：每行 (w+1)/2 字节，左像素在高 4bit；
    同时产出 ext——每行首/末非空列下标（板端跳过整段空白，空行记 1,0 使首>末）。"""
    h, w = a4.shape
    pad = np.zeros((h, w + (w & 1)), np.uint8)  # 奇数宽补一列空像素凑偶
    pad[:, :w] = a4
    bits = (pad[:, 0::2] << 4) | pad[:, 1::2]
    ext = []
    for row in a4:
        nz = np.nonzero(row)[0]
        ext += [int(nz[0]), int(nz[-1])] if len(nz) else [1, 0]
    return bits.flatten().tolist(), ext


def render_glyph(font, ch):
    """渲染单字符：返回 (灰度位图, 左轴承 x0, 顶轴承 y0)。
    anchor="ls" 表示以基线为原点——y0 为负（字形通常高于基线）。"""
    x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")
    w, h = max(1, x1 - x0), max(1, y1 - y0)
    img = Image.new("L", (w, h), 0)
    ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
    return np.array(img), x0, y0


def trim(a):
    """裁掉位图四周的空白边：返回 (裁后位图, x 偏移, y 偏移)。"""
    ys, xs = np.nonzero(a)
    if not len(ys):
        return np.zeros((1, 1), np.uint8), 0, 0  # 空白字符（如空格）→ 1×1 空掩码
    return a[ys.min():ys.max() + 1, xs.min():xs.max() + 1], int(xs.min()), int(ys.min())


class Out:
    """收集 .h（extern 声明）与 .cpp（数组定义）两路输出。"""

    def __init__(self):
        self.h, self.c = [], []

    def arr(self, ctype, name, data, per_line=24):
        """生成一个 C 数组定义，data 每行 per_line 个元素。"""
        lines = []
        for i in range(0, len(data), per_line):
            lines.append("  " + ", ".join(str(v) for v in data[i:i + per_line]) + ",")
        self.c.append(f"static const {ctype} {name}[] = {{\n" + "\n".join(lines) + "\n};")


def do_font(out, name, path, size, chars, preview):
    """渲染一个字体资源：全部字符 → bits/ext/codes/glyphs 数组 + CnFont 常量。
    返回估算的 Flash 占用字节数（bits+ext 各 1B/元素，glyph 20B/字模，code 4B）。"""
    font = ImageFont.truetype(path, size)
    ascent, descent = font.getmetrics()   # 上沿/下沿：行高与基线位置由此而来
    line = ascent + descent
    codes = sorted(set(ord(c) for c in chars))  # 全字集去重 + 升序（板端二分查找的前提）
    bits, ext, glyphs, missing = [], [], [], []
    sheet = []  # 预览用位图
    for cp in codes:
        ch = chr(cp)
        # 字体没有该字形（getmask 无非空 bbox）→ 记入 missing 并跳过，板端显示为空白
        if ch != " " and not font.getmask(ch).getbbox():
            missing.append(ch)
            continue
        a, x0, y0 = render_glyph(font, ch)
        a, tx, ty = trim(a)               # 裁掉空白边，省 Flash 也省绘制像素
        a4 = q4(a)                        # 8bit → 4bit 抗锯齿
        b, e = pack4(a4)
        adv = int(round(font.getlength(ch)))  # 步进宽度：笔尖到下一字符笔尖
        # 字模元数据：宽、高、从笔尖的 x 偏移、从行顶的 y 偏移、步进、bits/ext 内偏移
        glyphs.append((cp, a4.shape[1], a4.shape[0], x0 + tx, ascent + y0 + ty, adv, len(bits), len(ext)))
        bits += b
        ext += e
        sheet.append(a)
    out.arr("uint8_t", f"{name}_bits", bits)
    out.arr("uint8_t", f"{name}_ext", ext)
    out.arr("uint32_t", f"{name}_codes", codes_sorted := [g[0] for g in glyphs])
    rows = [f"  {{{w}, {h}, {ox}, {oy}, {adv}, {name}_bits + {bo}, {name}_ext + {eo}}},"
            for cp, w, h, ox, oy, adv, bo, eo in glyphs]
    out.c.append(f"static const CnMask {name}_glyphs[] = {{\n" + "\n".join(rows) + "\n};")
    out.c.append(f"const CnFont {name} = {{{size}, {line}, {ascent}, {len(glyphs)}, "
                 f"{name}_codes, {name}_glyphs}};")
    out.h.append(f"extern const CnFont {name};  // {os.path.basename(path)} {size}px，"
                 f"{len(glyphs)} 字，行高 {line}，基线 {ascent}")
    if missing:
        print(f"  {name}: 字体缺字形 {len(missing)} 个: {''.join(missing[:60])}"
              + ("…" if len(missing) > 60 else ""))
    # 预览图：全部字形一字排开（宽限 4000px，核验字形质量用）
    W = sum(a.shape[1] + 4 for a in sheet) + 4
    H = max((a.shape[0] for a in sheet), default=1) + 8
    im = Image.new("L", (min(W, 4000), H), 0)
    x = 4
    for a in sheet:
        if x + a.shape[1] > im.width:
            break
        im.paste(Image.fromarray(a), (x, 4))
        x += a.shape[1] + 4
    im.save(os.path.join(preview, f"font_{name}.png"))
    return len(bits) + len(ext) + len(glyphs) * 20 + len(glyphs) * 4


def main():
    conf = os.path.join(ROOT, "tools", "cn.conf")
    if not os.path.exists(conf):
        sys.exit(f"找不到 {conf}")
    os.makedirs(PREVIEW, exist_ok=True)
    os.makedirs(OUT_DIR, exist_ok=True)
    out = Out()
    total = 0
    for raw in open(conf, encoding="utf-8"):
        p = shlex.split(raw, comments=True)  # # 起注释；引号内 # 是普通字符
        if not p:
            continue
        if p[0] != "font":
            sys.exit(f"本脚本只支持 font 行（图片资源未移植）: {raw.strip()}")
        name, font_file, size = p[1], p[2], int(p[3])
        chars = ""
        for s in p[4:]:
            if s.startswith("@"):
                print(f"  警告: 可变字体轴 {s} 已忽略（HarmonyOS Sans SC 为静态字体）")
                continue
            chars += chr(int(s, 16)) if re.fullmatch(r"0x[0-9a-fA-F]+", s) else SETS.get(s, s)
        n = do_font(out, name, os.path.join(FONTS, font_file), size, chars, PREVIEW)
        total += n
        print(f"  font  {name:8} {size}px  {n / 1024:7.1f} KB")
    head = "// 由 tools/cn_assets.py 从 tools/cn.conf 生成 — 手改无效，重跑脚本会覆盖。\n"
    with open(os.path.join(OUT_DIR, "cn_assets.h"), "w", encoding="utf-8") as f:
        f.write(head + '#pragma once\n#include "core/CnFontDefs.h"\n\n' + "\n".join(out.h) + "\n")
    with open(os.path.join(OUT_DIR, "cn_assets.cpp"), "w", encoding="utf-8") as f:
        f.write(head + '#include "cn_assets.h"\n\n' + "\n\n".join(out.c) + "\n")
    print(f"合计 ≈{total / 1024 / 1024:.2f} MB → main/app/resources/cn_assets.*，"
          f"预览 → tools/preview/")


if __name__ == "__main__":
    main()
