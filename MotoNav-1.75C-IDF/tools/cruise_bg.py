#!/usr/bin/env python3
"""巡航仪表背景图 → RGB565 裸数组（PLAN-035）。

用法:
    python tools/cruise_bg.py                 # 默认读 res/background.png
    python tools/cruise_bg.py 别的图.png       # 临时指定其它源图

默认源图: res/background.png（项目内，换图直接覆盖这个文件即可）
输出:
    main/app/resources/cruise_bg.h   声明 + 尺寸常量（W/H）
    main/app/resources/cruise_bg.cpp W*H 个 uint16_t (RGB565, 行优先)

手改输出无效；换图后重跑本脚本覆盖，再重新编译烧录。
依赖: Pillow（python -m pip install pillow）
"""
import os
import sys

try:
    from PIL import Image
except ImportError:
    raise SystemExit("缺少 Pillow，请先执行: python -m pip install pillow")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_SRC = os.path.join(ROOT, "res", "background.png")
OUT_DIR = os.path.join(ROOT, "main", "app", "resources")


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_SRC
    if not os.path.isfile(src):
        raise SystemExit("找不到源图: " + src + "\n请把图片放到 res/background.png 或传入完整路径")

    im = Image.open(src)
    if im.mode == "RGBA":
        alpha = im.getchannel("A").getextrema()
        if alpha != (255, 255):
            print("提示：图片含半透明像素 alpha=%s，将直接丢弃 alpha（RGB 通道不预乘），"
                  "半透明处可能偏亮。建议先用图像工具合成到黑底。" % (alpha,))
    im = im.convert("RGB")
    w, h = im.size
    if w != 466 or h != 466:
        print("警告：图片是 %dx%d，屏幕是 466x466；固件按生成的 W/H 从 (0,0) 贴图，"
              "尺寸不符会留黑边或裁切。" % (w, h))

    values = [rgb565(r, g, b) for (r, g, b) in im.getdata()]

    os.makedirs(OUT_DIR, exist_ok=True)
    hdr = os.path.join(OUT_DIR, "cruise_bg.h")
    cpp = os.path.join(OUT_DIR, "cruise_bg.cpp")

    with open(hdr, "w", encoding="utf-8") as f:
        f.write("// 由 tools/cruise_bg.py 生成 — 手改无效，换图后重跑脚本覆盖。\n")
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("namespace CruiseBg {\n")
        f.write("static const int W = %d;\n" % w)
        f.write("static const int H = %d;\n" % h)
        f.write("extern const uint16_t pixels[W * H];\n")
        f.write("}  // namespace CruiseBg\n")

    with open(cpp, "w", encoding="utf-8") as f:
        f.write("// 由 tools/cruise_bg.py 从 %s 生成 — 手改无效。\n"
                % os.path.relpath(src, ROOT).replace("\\", "/"))
        f.write('#include "cruise_bg.h"\n\n')
        f.write("const uint16_t CruiseBg::pixels[CruiseBg::W * CruiseBg::H] = {\n")
        for i in range(0, len(values), 12):
            chunk = values[i:i + 12]
            f.write("  " + ", ".join("0x%04X" % v for v in chunk) + ",\n")
        f.write("};\n")

    print("源图: %s" % src)
    print("尺寸: %dx%d  像素: %d  RGB565: %.1f KiB" % (w, h, len(values), len(values) * 2 / 1024.0))
    print("已生成: %s" % hdr)
    print("已生成: %s" % cpp)
    print("下一步: 重新编译并烧录固件（脚本不会自动编译）")


if __name__ == "__main__":
    main()
