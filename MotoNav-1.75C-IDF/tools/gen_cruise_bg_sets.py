#!/usr/bin/env python3
"""生成巡航背景多套索引层 + 第 1 套静态背景裸数组（PLAN-045，T-064 改静态；PLAN-048/T-068 扩第 2 套用户图）。

素材（固定，无需传参）：
  res/bg4-2.png   1536x1536 RGB，cover 到 466x466，作为第 1 套静态背景

产出：
  main/app/resources/cruise_bg2.{h,cpp}     第 1 套 RGB565 裸数组
  main/app/resources/cruise_bg_sets.{h,cpp}  多套背景索引层（COUNT=3：内置两套 + 用户上传套）
  tools/preview/cruise_bg_set_1.png          PC 预览（烧录前看构图）

第 0 套（现有 cruise_bg.{h,cpp}）不重新生成、不修改，保持已验收字节不变。
历史：第 1 套原为 bg4 四帧动图，用户要求改静态（动图不要了），故脚本简化为单帧。

复用 cruise_bg.py 的 cover466/rgb565/flat_pixels 纯函数，逻辑与现有脚本一致。
用法：在项目根 MotoNav-1.75C-IDF/ 下执行
  python tools/gen_cruise_bg_sets.py
依赖：Pillow
"""
import os

try:
    from PIL import Image
except ImportError:
    raise SystemExit("缺少 Pillow，请先执行: python -m pip install pillow")

from cruise_bg import ROOT, OUT_DIR, SIZE, rgb565, flat_pixels, cover466

BG2_SRC = os.path.join(ROOT, "res", "bg4-2.png")
PREVIEW_DIR = os.path.join(ROOT, "tools", "preview")
TOOL_NOTE = "tools/gen_cruise_bg_sets.py"
NS_BG2 = "CruiseBg2"


def emit_bg2(values, src_note):
    """输出第 1 套静态背景的头文件 + 数组源码。"""
    hdr = os.path.join(OUT_DIR, "cruise_bg2.h")
    cpp = os.path.join(OUT_DIR, "cruise_bg2.cpp")
    with open(hdr, "w", encoding="utf-8") as f:
        f.write("// 由 %s 生成 — 手改无效，换图后重跑脚本覆盖。\n" % TOOL_NOTE)
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("namespace %s {\n" % NS_BG2)
        f.write("static const int W = %d;\n" % SIZE)
        f.write("static const int H = %d;\n" % SIZE)
        f.write("extern const uint16_t pixels[W * H];\n")
        f.write("}  // namespace %s\n" % NS_BG2)

    with open(cpp, "w", encoding="utf-8") as f:
        f.write("// 由 %s 从 %s 生成 — 手改无效。\n" % (TOOL_NOTE, src_note))
        f.write('#include "cruise_bg2.h"\n\n')
        f.write("const uint16_t %s::pixels[%s::W * %s::H] = {\n" % (NS_BG2, NS_BG2, NS_BG2))
        for i in range(0, len(values), 12):
            chunk = values[i:i + 12]
            f.write("  " + ", ".join("0x%04X" % v for v in chunk) + ",\n")
        f.write("};\n")


def emit_sets():
    """输出多套背景索引层。第 0/1 套均静态；加动图套时手改三处 switch 与 COUNT。"""
    hdr = os.path.join(OUT_DIR, "cruise_bg_sets.h")
    cpp = os.path.join(OUT_DIR, "cruise_bg_sets.cpp")
    with open(hdr, "w", encoding="utf-8") as f:
        f.write("// 由 %s 生成 — 手改无效，加套后重跑脚本覆盖。\n" % TOOL_NOTE)
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("namespace CruiseBgSets {\n")
        f.write("static const int COUNT = 3;   // 第0/1套内置静态 + 第2套用户上传（PLAN-048）\n")
        f.write("int frameCount(int set);\n")
        f.write("int fps(int set);\n")
        f.write("const uint16_t *frame(int set, int sub);\n")
        f.write("// 用户背景像素（PSRAM），由 UserBackground 在 mount/commit 后赋值；nullptr 时 frame(2) 回退内置。\n")
        f.write("extern const uint16_t *userPixels;\n")
        f.write("}  // namespace CruiseBgSets\n")

    with open(cpp, "w", encoding="utf-8") as f:
        f.write("// 由 %s 生成 — 手改无效。\n" % TOOL_NOTE)
        f.write('#include "cruise_bg_sets.h"\n')
        f.write('#include "cruise_bg.h"\n')
        f.write('#include "cruise_bg2.h"\n')
        f.write("\nnamespace CruiseBgSets {\n\n")
        f.write("const uint16_t *userPixels = nullptr;   // UserBackground 挂载后指向 PSRAM 像素\n\n")
        f.write("int frameCount(int set) {\n")
        f.write("  switch (set) {\n")
        f.write("    case 0: return 1;\n")
        f.write("    case 1: return 1;\n")
        f.write("    case 2: return 1;\n")
        f.write("    default: return 1;\n")
        f.write("  }\n}\n\n")
        f.write("int fps(int set) {\n")
        f.write("  (void)set;\n")
        f.write("  return 0;   // 三套均静态，不换帧\n")
        f.write("}\n\n")
        f.write("const uint16_t *frame(int set, int sub) {\n")
        f.write("  (void)sub;\n")
        f.write("  switch (set) {\n")
        f.write("    case 0: return CruiseBg::pixels;\n")
        f.write("    case 1: return CruiseBg2::pixels;\n")
        f.write("    case 2: return userPixels ? userPixels : CruiseBg::pixels;   // 未上传/PSRAM失败 → 回退内置\n")
        f.write("    default: return CruiseBg::pixels;\n")
        f.write("  }\n}\n\n")
        f.write("}  // namespace CruiseBgSets\n")


def main():
    if not os.path.isfile(BG2_SRC):
        raise SystemExit("找不到素材: " + BG2_SRC)
    if not os.path.isfile(os.path.join(OUT_DIR, "cruise_bg.h")):
        raise SystemExit("找不到第 0 套资源 cruise_bg.h，请先运行 tools/gen_cruise_bg.py")

    os.makedirs(OUT_DIR, exist_ok=True)
    os.makedirs(PREVIEW_DIR, exist_ok=True)

    print("=== 第 1 套：静态背景 bg4-2.png ===")
    im = cover466(Image.open(BG2_SRC).convert("RGB"), "bg4-2.png")
    values = [rgb565(r, g, b) for (r, g, b) in flat_pixels(im)]
    if len(values) != SIZE * SIZE:
        raise SystemExit("像素数错误: %d" % len(values))
    emit_bg2(values, "res/bg4-2.png")
    im.save(os.path.join(PREVIEW_DIR, "cruise_bg_set_1.png"))
    print("  %d px / %.1f KiB" % (len(values), len(values) * 2 / 1024.0))

    emit_sets()
    print("=== 索引层 ===")
    print("  COUNT=3  第0套=静态  第1套=静态（bg4-2）  第2套=用户上传（userPixels，源码动态挂载）")
    print("产出: cruise_bg2.{h,cpp} + cruise_bg_sets.{h,cpp}")
    print("预览: tools/preview/cruise_bg_set_1.png")
    print("下一步: 重新编译并烧录固件（脚本不会自动编译）")


if __name__ == "__main__":
    main()
