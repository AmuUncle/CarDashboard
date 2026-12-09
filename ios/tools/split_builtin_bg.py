# -*- coding: utf-8 -*-
"""
PLAN-058 / T-080：把 ios/res/bg/bg (1)~(4).png 四张 3x3 九宫格拼图，
拆成 36 张 466x466 的 JPEG，写入 Assets.xcassets/BuiltinBg01..36.imageset/。

一次性工具，可重复运行覆盖产物。需要 Pillow：python3 -m pip install pillow

顺序：bg(1)->01..09, bg(2)->10..18, bg(3)->19..27, bg(4)->28..36
每格从左到右、从上到下。原图 1254x1254，格边长 418，居中圆形构图，
缩放到 466x466 后圆正好内切，圆屏裁切落在圆内、黑角在屏幕外。

产物：每个 imageset 含 builtinNN.jpg + Contents.json。
xcassets 整目录已在 pbxproj 注册为 Resources，无需改工程文件。
"""
import os
from PIL import Image

TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
IOS_DIR = os.path.dirname(TOOLS_DIR)
SRC_DIR = os.path.join(IOS_DIR, "res", "bg")
OUT_DIR = os.path.join(IOS_DIR, "MotoNav", "Assets.xcassets")
SIDE = 466
QUALITY = 82
CELL = 418  # 1254 / 3

CONTENTS = """{
  "images" : [
    {
      "filename" : "builtin%02d.jpg",
      "idiom" : "universal",
      "scale" : "1x"
    }
  ],
  "info" : {
    "author" : "xcode",
    "version" : 1
  }
}
"""


def main():
    n = 0
    for sheet_id in range(1, 5):
        src = os.path.join(SRC_DIR, "bg (%d).png" % sheet_id)
        if not os.path.isfile(src):
            raise SystemExit("找不到源图: " + src)
        im = Image.open(src).convert("RGB")
        w, h = im.size
        if w != CELL * 3 or h != CELL * 3:
            raise SystemExit("源图尺寸异常 %s: %dx%d (期望 %dx%d)" % (src, w, h, CELL * 3, CELL * 3))
        for row in range(3):
            for col in range(3):
                n += 1
                box = (col * CELL, row * CELL, (col + 1) * CELL, (row + 1) * CELL)
                cell = im.crop(box).resize((SIDE, SIDE), Image.LANCZOS)
                set_dir = os.path.join(OUT_DIR, "BuiltinBg%02d.imageset" % n)
                os.makedirs(set_dir, exist_ok=True)
                jpg = os.path.join(set_dir, "builtin%02d.jpg" % n)
                cell.save(jpg, "JPEG", quality=QUALITY, optimize=True)
                with open(os.path.join(set_dir, "Contents.json"), "w", encoding="utf-8") as f:
                    f.write(CONTENTS % n)
                print("BuiltinBg%02d <- bg(%d) r%dc%d" % (n, sheet_id, row + 1, col + 1))
    print("完成：%d 张，输出目录 %s" % (n, OUT_DIR))


if __name__ == "__main__":
    main()
