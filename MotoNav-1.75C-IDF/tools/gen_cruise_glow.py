#!/usr/bin/env python3
"""巡航超速红环 → alpha 遮罩 RLE（PLAN-044，运行时叠加方案）。

红环素材颜色恒定纯红 (255,0,0)，只有 alpha 在变，因此只存 alpha 通道，
颜色在板端 CruiseGlow.h 里硬编码。相比预合成整张超速背景（424 KiB），
本资源只有 66.6 KiB，且动图背景下每帧共用同一份，不会 ×2。

素材: res/red_edge_glow_466_20pct_w30.png（466x466 RGBA）
编码: 顺序 RLE，每组 2 字节 [run-1][alpha]，run>256 自动拆段
输出: main/app/resources/cruise_glow.{h,cpp}
      namespace CruiseGlow { W,H,SEGMENTS,rle[] }

用法: python tools/gen_cruise_glow.py
依赖: Pillow（python -m pip install pillow）
"""
import os

try:
    from PIL import Image
except ImportError:
    raise SystemExit("缺少 Pillow，请先执行: python -m pip install pillow")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "res", "red_edge_glow_466_20pct_w30.png")
OUT_DIR = os.path.join(ROOT, "main", "app", "resources")
MAX_RUN = 256  # run-1 存在 uint8 里，故单段最多 256 像素


def main():
    if not os.path.isfile(SRC):
        raise SystemExit("找不到红环素材: " + SRC)

    im = Image.open(SRC).convert("RGBA")
    w, h = im.size
    alpha = im.getchannel("A")
    getter = getattr(alpha, "get_flattened_data", None)
    vals = list(getter() if getter is not None else alpha.getdata())
    total = w * h
    assert len(vals) == total, "alpha 长度与图像尺寸不符"

    # 顺序 RLE + 拆段（run>MAX_RUN）
    segs = []  # (run, alpha)
    p = 0
    while p < total:
        v = vals[p]
        n = 1
        while p + n < total and vals[p + n] == v and n < 65535:
            n += 1
        left = n
        while left > MAX_RUN:
            segs.append((MAX_RUN, v))
            left -= MAX_RUN
        segs.append((left, v))
        p += n  # 用原始 run 推进，不能用被拆段改小的 left

    # 校验：展开长度 = 总像素；alpha 合法
    assert sum(n for n, _ in segs) == total, "RLE 展开长度不符"
    assert all(0 <= v <= 255 for _, v in segs), "alpha 越界"

    rle = bytearray()
    for n, v in segs:
        rle.append(n - 1)  # run-1 存 uint8
        rle.append(v)

    os.makedirs(OUT_DIR, exist_ok=True)
    hdr = os.path.join(OUT_DIR, "cruise_glow.h")
    cpp = os.path.join(OUT_DIR, "cruise_glow.cpp")
    note = "tools/gen_cruise_glow.py"

    with open(hdr, "w", encoding="utf-8") as f:
        f.write("// 由 %s 生成 — 手改无效，换红环素材后重跑脚本覆盖。\n" % note)
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("namespace CruiseGlow {\n")
        f.write("static const int W = %d;\n" % w)
        f.write("static const int H = %d;\n" % h)
        f.write("static const int SEGMENTS = %d;\n" % len(segs))
        f.write("// 顺序 RLE: 每段 [run-1][alpha]，run 取值为 stored+1，展开共 W*H 像素。\n")
        f.write("extern const uint8_t rle[SEGMENTS * 2];\n")
        f.write("}  // namespace CruiseGlow\n")

    with open(cpp, "w", encoding="utf-8") as f:
        f.write("// 由 %s 从 res/red_edge_glow_466_20pct_w30.png 生成 — 手改无效。\n" % note)
        f.write("// 颜色恒定纯红 (31,0,0) 不存，只存 alpha；板端按移位近似混合。\n")
        f.write('#include "cruise_glow.h"\n\n')
        f.write("const uint8_t CruiseGlow::rle[CruiseGlow::SEGMENTS * 2] = {\n")
        for i in range(0, len(rle), 16):
            chunk = rle[i:i + 16]
            f.write("  " + ", ".join("0x%02X" % b for b in chunk) + ",\n")
        f.write("};\n")

    nz = sum(n for n, v in segs if v > 0)
    print("素材: %s (%dx%d)" % (SRC, w, h))
    print("RLE 段数: %d  字节数: %d B = %.1f KiB" % (len(segs), len(rle), len(rle) / 1024.0))
    print("可见像素(alpha>0): %d (%.1f%%)" % (nz, nz * 100.0 / total))
    print("展开校验: %d = %d PASS" % (sum(n for n, _ in segs), total))
    print("已生成 cruise_glow.{h,cpp}")
    print("下一步: 重新编译并烧录固件（脚本不会自动编译）")


if __name__ == "__main__":
    main()
