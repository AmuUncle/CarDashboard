#!/usr/bin/env python3
"""一键生成巡航「正常背景图 + 超速图」RGB565 数组（固定素材，无需传参）。

素材（相对项目根，均为当前选定版本）：
  背景     : res/background3.jpeg                （1000x1000，cover 到 466x466）
  超速红环 : res/red_edge_glow_466_20pct_w30.png （466x466 RGBA 独立环，alpha 合成到背景）

产出：
  main/app/resources/cruise_bg.{h,cpp}      正常背景   namespace CruiseBg
  main/app/resources/cruise_bg_over.{h,cpp} 超速背景   namespace CruiseBgOver
  tools/preview/cruise_bg_normal.png         正常背景 PC 预览（466x466）
  tools/preview/cruise_bg_over.png           超速背景 PC 预览（红环合成后）

与 tools/cruise_bg.py 的关系：
  本脚本复用其 cover466/rgb565/flat_pixels 纯函数，固定本套素材路径，
  并额外输出 PC 预览，便于烧录前先确认合成效果。
  通用换图（任意路径 / 整图直用）仍用 tools/cruise_bg.py。

用法：在项目根 MotoNav-1.75C-IDF/ 下执行
  python tools/gen_cruise_bg.py
依赖：Pillow（python -m pip install pillow）
"""
import os

try:
    from PIL import Image
except ImportError:
    raise SystemExit("缺少 Pillow，请先执行: python -m pip install pillow")

# 复用通用脚本的纯函数（cover 缩放 / RGB565 / 像素迭代），逻辑与通用脚本完全一致
from cruise_bg import ROOT, OUT_DIR, SIZE, rgb565, flat_pixels, cover466

BG_SRC = os.path.join(ROOT, "res", "background3.jpeg")
GLOW_SRC = os.path.join(ROOT, "res", "red_edge_glow_466_20pct_w30.png")
PREVIEW_DIR = os.path.join(ROOT, "tools", "preview")
TOOL_NOTE = "tools/gen_cruise_bg.py"


def emit(hdr_name, cpp_name, ns, values, src_note):
    """输出一组头文件 + 数组源码（注释标明本脚本与素材来源）。"""
    hdr = os.path.join(OUT_DIR, hdr_name)
    cpp = os.path.join(OUT_DIR, cpp_name)
    with open(hdr, "w", encoding="utf-8") as f:
        f.write("// 由 %s 生成 — 手改无效，换图后重跑脚本覆盖。\n" % TOOL_NOTE)
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("namespace %s {\n" % ns)
        f.write("static const int W = %d;\n" % SIZE)
        f.write("static const int H = %d;\n" % SIZE)
        f.write("extern const uint16_t pixels[W * H];\n")
        f.write("}  // namespace %s\n" % ns)

    with open(cpp, "w", encoding="utf-8") as f:
        f.write("// 由 %s 从 %s 生成 — 手改无效。\n" % (TOOL_NOTE, src_note))
        f.write('#include "%s"\n\n' % hdr_name)
        f.write("const uint16_t %s::pixels[%s::W * %s::H] = {\n" % (ns, ns, ns))
        for i in range(0, len(values), 12):
            chunk = values[i:i + 12]
            f.write("  " + ", ".join("0x%04X" % v for v in chunk) + ",\n")
        f.write("};\n")


def main():
    for path, label in ((BG_SRC, "背景图"), (GLOW_SRC, "超速红环")):
        if not os.path.isfile(path):
            raise SystemExit("找不到%s: %s" % (label, path))

    # 1. 正常背景：cover 到 466x466，转 RGB
    bg = cover466(Image.open(BG_SRC).convert("RGB"), "背景图")
    normal = [rgb565(r, g, b) for (r, g, b) in flat_pixels(bg)]

    # 2. 超速背景：独立红环按 alpha 合成到背景上
    glow = cover466(Image.open(GLOW_SRC).convert("RGBA"), "超速红环")
    if glow.getchannel("A").getextrema() == (0, 0):
        raise SystemExit("超速红环完全透明，请检查素材: " + GLOW_SRC)
    over_img = Image.alpha_composite(bg.convert("RGBA"), glow).convert("RGB")
    over = [rgb565(r, g, b) for (r, g, b) in flat_pixels(over_img)]

    os.makedirs(OUT_DIR, exist_ok=True)
    bg_note = os.path.relpath(BG_SRC, ROOT).replace("\\", "/")
    glow_note = os.path.relpath(GLOW_SRC, ROOT).replace("\\", "/")
    emit("cruise_bg.h", "cruise_bg.cpp", "CruiseBg", normal, bg_note)
    emit("cruise_bg_over.h", "cruise_bg_over.cpp", "CruiseBgOver", over,
         "%s + %s (alpha 合成)" % (bg_note, glow_note))

    # 3. PC 预览（烧录前先确认合成效果）
    os.makedirs(PREVIEW_DIR, exist_ok=True)
    bg.save(os.path.join(PREVIEW_DIR, "cruise_bg_normal.png"))
    over_img.save(os.path.join(PREVIEW_DIR, "cruise_bg_over.png"))

    print("背景: %s" % BG_SRC)
    print("超速红环: %s（alpha 合成）" % GLOW_SRC)
    print("尺寸: %dx%d  每张 %d 像素 / %.1f KiB（RGB565）" % (
        SIZE, SIZE, len(normal), len(normal) * 2 / 1024.0))
    print("已生成 cruise_bg.{h,cpp}      正常背景")
    print("已生成 cruise_bg_over.{h,cpp} 超速背景（红环预合成）")
    print("预览: tools/preview/cruise_bg_normal.png / cruise_bg_over.png")
    print("下一步: 重新编译并烧录固件（脚本不会自动编译）")


if __name__ == "__main__":
    main()
