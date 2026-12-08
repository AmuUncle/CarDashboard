#!/usr/bin/env python3
"""巡航仪表背景图 → RGB565 裸数组（PLAN-035 / PLAN-038）。

用法:
    python tools/cruise_bg.py                          # 默认背景 + 默认超速素材
    python tools/cruise_bg.py 别的图.png                # 临时指定其它背景图
    python tools/cruise_bg.py 别的图.png 别的素材.png    # 临时指定背景 + 超速素材

默认源图: res/background.png（项目内，换图直接覆盖这个文件即可）
默认超速素材: res/warning_ring_full_scene_edge_20pct_w30.png
    这是「整张超速场景图」——红环已烘焙进画面，无需透明通道。
    传入带 alpha 的独立环贴图时自动走 alpha 合成（兼容旧的 red_edge_glow 素材）。
非 466x466 的图会自动等比缩放 + 居中裁切到 466x466（cover 模式，不拉伸变形）。
输出:
    main/app/resources/cruise_bg.{h,cpp}       正常背景 namespace CruiseBg
    main/app/resources/cruise_bg_over.{h,cpp}  超速背景 namespace CruiseBgOver

手改输出无效；换图后重跑本脚本覆盖，再重新编译烧录。
素材缺失时直接报错退出，绝不生成不同步的半成品。
依赖: Pillow（python -m pip install pillow）
"""
import os
import sys
import math

try:
    from PIL import Image
except ImportError:
    raise SystemExit("缺少 Pillow，请先执行: python -m pip install pillow")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_SRC = os.path.join(ROOT, "res", "background.png")
DEFAULT_GLOW = os.path.join(ROOT, "res", "warning_ring_full_scene_edge_20pct_w30.png")
OUT_DIR = os.path.join(ROOT, "main", "app", "resources")
SIZE = 466


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def flat_pixels(im):
    """Pillow 14 移除了 getdata()，新接口优先、旧版本兜底。"""
    getter = getattr(im, "get_flattened_data", None)
    return getter() if getter is not None else im.getdata()


def cover466(im, label):
    """等比缩放 + 居中裁切到 466x466（cover），保持原模式（RGB/RGBA 都可）。"""
    w, h = im.size
    if w == SIZE and h == SIZE:
        return im
    scale = max(SIZE / float(w), SIZE / float(h))
    nw, nh = int(math.ceil(w * scale)), int(math.ceil(h * scale))
    im = im.resize((nw, nh), Image.LANCZOS)
    left, top = (nw - SIZE) // 2, (nh - SIZE) // 2
    print("提示：%s 是 %dx%d，已等比缩放并居中裁切到 466x466（不拉伸变形）" % (label, w, h))
    return im.crop((left, top, left + SIZE, top + SIZE))


def emit(hdr_name, cpp_name, ns, values, src_note):
    """输出一组头文件 + 数组源码。"""
    hdr = os.path.join(OUT_DIR, hdr_name)
    cpp = os.path.join(OUT_DIR, cpp_name)
    with open(hdr, "w", encoding="utf-8") as f:
        f.write("// 由 tools/cruise_bg.py 生成 — 手改无效，换图后重跑脚本覆盖。\n")
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("namespace %s {\n" % ns)
        f.write("static const int W = %d;\n" % SIZE)
        f.write("static const int H = %d;\n" % SIZE)
        f.write("extern const uint16_t pixels[W * H];\n")
        f.write("}  // namespace %s\n" % ns)

    with open(cpp, "w", encoding="utf-8") as f:
        f.write("// 由 tools/cruise_bg.py 从 %s 生成 — 手改无效。\n" % src_note)
        f.write('#include "%s"\n\n' % hdr_name)
        f.write("const uint16_t %s::pixels[%s::W * %s::H] = {\n" % (ns, ns, ns))
        for i in range(0, len(values), 12):
            chunk = values[i:i + 12]
            f.write("  " + ", ".join("0x%04X" % v for v in chunk) + ",\n")
        f.write("};\n")
    return hdr, cpp


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SRC
    glow_src = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_GLOW

    if not os.path.isfile(src):
        raise SystemExit("找不到背景图: " + src + "\n请把图片放到 res/background.png 或传入完整路径")
    if not os.path.isfile(glow_src):
        raise SystemExit("找不到超速素材: " + glow_src +
                         "\n请放回 res/warning_ring_full_scene_edge_20pct_w30.png 或传入完整路径"
                         "（不允许生成半成品）")

    # 1. 正常背景
    bg = Image.open(src)
    if bg.mode == "RGBA":
        alpha = bg.getchannel("A").getextrema()
        if alpha != (255, 255):
            print("提示：背景图含半透明像素 alpha=%s，将直接丢弃 alpha（RGB 通道不预乘），"
                  "半透明处可能偏亮。建议先用图像工具合成到黑底。" % (alpha,))
    bg = cover466(bg.convert("RGB"), "背景图")
    normal = [rgb565(r, g, b) for (r, g, b) in flat_pixels(bg)]

    # 2. 超速背景：自动识别素材格式
    #    a) 完整场景图（RGB / 全不透明）：红环已烘焙进画面，直接 cover466 使用
    #    b) 独立环贴图（RGBA 含半透明）：alpha 合成到正常背景上（兼容旧素材）
    glow_raw = Image.open(glow_src)
    alpha_ch = "A" if glow_raw.mode == "RGBA" else ("L" if glow_raw.mode == "LA" else None)
    has_alpha = alpha_ch is not None and glow_raw.getchannel(alpha_ch).getextrema()[0] < 255
    if has_alpha:
        glow = cover466(glow_raw.convert("RGBA"), "红环素材")
        if glow.getchannel("A").getextrema() == (0, 0):
            raise SystemExit("红环素材完全透明，没有可见内容，请检查文件: " + glow_src)
        over_img = Image.alpha_composite(bg.convert("RGBA"), glow).convert("RGB")
        mode_note = "alpha 合成"
    else:
        over_img = cover466(glow_raw.convert("RGB"), "超速场景图")
        mode_note = "整图直用"
    over = [rgb565(r, g, b) for (r, g, b) in flat_pixels(over_img)]

    os.makedirs(OUT_DIR, exist_ok=True)
    src_note = os.path.relpath(src, ROOT).replace("\\", "/")
    glow_note = os.path.relpath(glow_src, ROOT).replace("\\", "/")
    emit("cruise_bg.h", "cruise_bg.cpp", "CruiseBg", normal, src_note)
    emit("cruise_bg_over.h", "cruise_bg_over.cpp", "CruiseBgOver", over,
         "%s + %s (%s)" % (src_note, glow_note, mode_note))

    print("背景: %s" % src)
    print("超速素材: %s（%s）" % (glow_src, mode_note))
    print("尺寸: %dx%d  每张 %d 像素 / %.1f KiB（RGB565）" % (SIZE, SIZE, len(normal), len(normal) * 2 / 1024.0))
    print("已生成 cruise_bg.{h,cpp}      正常背景")
    print("已生成 cruise_bg_over.{h,cpp} 超速背景（红环预合成）")
    print("下一步: 重新编译并烧录固件（脚本不会自动编译）")


if __name__ == "__main__":
    main()
