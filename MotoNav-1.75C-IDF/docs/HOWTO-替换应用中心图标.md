# 如何替换应用中心图标

应用中心的 9 个图标是编进固件的静态资源（APPI v1 格式，RGB565 + 4bit alpha RLE）。换图标**不需要改任何 C/C++ 代码**，只要替换 9 张 PNG → 跑一个脚本 → 重新编译烧录。

相关文件：

| 文件 | 作用 | 要不要手动改 |
|---|---|---|
| `res/apps/app (1).png` … `app (9).png` | **源图**，你以后换的就是这 9 个文件（含空格和括号，文件名必须一字不差） | ✅ 换图覆盖它们 |
| `tools/apps_pack.py` | 打包脚本（缩放 + 量化 + RLE，一次生成 3 个产物） | ❌ 不用动 |
| `main/app/resources/apps_icons.cpp` | 图标数据（编进 app rodata，走 XIP，不占 PSRAM） | ❌ 脚本生成，手改无效 |
| `main/app/resources/apps_icons.h` | 常量声明（`APPI_ICON_COUNT` 等） | ❌ 脚本生成，手改无效 |
| `main/app/resources/apps_icons.bin` | 打包出的裸 bin（给脚本 `--verify` 校验用，固件不读它） | ❌ 脚本生成 |
| `main/app/src/core/AppsIcons.h` | 板端解码器（`drawIconScaled` 等） | ❌ 已接好，不用动 |
| `main/app/src/pages/AppCenter.h` | 九宫格绘制与触摸反馈 | ❌ 已接好，不用动 |
| `main/CMakeLists.txt` | 已包含 `app/resources/apps_icons.cpp` | ❌ 不用动 |

---

## 一、准备图片

要求：

- **必须是 9 张**，文件名固定 `app (1).png` 到 `app (9).png`（注意 `app` 和 `(` 之间有一个空格）。缺任何一张脚本会直接报错退出，不会生成半成品。
- **务必用正方形图**（推荐 ≥128×128，如 256×256、512×512）。脚本会把图**直接缩放到 64×64**，不是等比缩放+裁切——长方形图会被**拉伸变形**。想保持比例，请自己先裁成正方形。
- **保留透明通道（RGBA）**：图标要透出深色卡片底，背景必须透明。半透明边缘可以保留，脚本会量化 alpha（≤8 视为全透明，其余量化成 16 级），复现柔和边缘。
- 格式用 PNG（推荐）或其他 Pillow 能读的常见格式；脚本统一 `convert("RGBA")` 后用 LANCZOS 缩放，能正确处理 alpha，不会出现黑边。
- **序号对应格子**：`app (1).png` = 九宫格第 1 格（当前是**资源监控**），依次到 `app (9).png` = 第 9 格。换之前确认好你要替换的是哪一格，别放错位。
- 颜色会被压成 RGB565，视觉上与原图有极轻微色差，属正常。

## 二、替换步骤

### 1. 覆盖源图

把你准备好的图片按序改名，覆盖到：

```
MotoNav-1.75C-IDF/res/apps/app (1).png
MotoNav-1.75C-IDF/res/apps/app (2).png
...
MotoNav-1.75C-IDF/res/apps/app (9).png
```

### 2. 运行打包脚本

在项目根目录 `MotoNav-1.75C-IDF/` 下打开终端，执行：

```bash
python tools/apps_pack.py
```

第一次运行需要 Pillow，没有就先装：

```bash
python -m pip install pillow
```

成功时输出类似：

```
  app (1):  5812 B  runs=137/42
  app (2):  6420 B  runs=150/38
  ...
APPI bin: 69632 B (68.0 KiB)
  写出 .../resources/apps_icons.bin
  写出 .../resources/apps_icons.cpp
  写出 .../resources/apps_icons.h
  校验预览 tools/preview/apps_icons_decoded.png
```

脚本会重新生成 `.bin / .cpp / .h` 三个文件，并输出一张解码后的预览图 `tools/preview/apps_icons_decoded.png`——**打开它核对一下 9 个图标的顺序和内容是否正确**，这一步能提前发现放错图、变形、透明底丢失等问题。

只想复核当前 bin、不重新打包时：

```bash
python tools/apps_pack.py --verify
```

### 3. 重新编译烧录

```bash
idf.py build
idf.py -p COM3 flash monitor
```

- 脚本**不会自动编译**，必须自己 build + flash。
- 只是换了图片内容，`apps_icons.cpp` 已参与编译，**增量编译即可**，不需要 `fullclean`。（除非你改了 CMakeLists 或分区表，那才需要 fullclean。）

## 三、常见问题

**Q：换了图但设备上还是旧图标？**
确认三步都做了：① 图片确实覆盖了 `res/apps/` 下对应文件名的 PNG；② 脚本重新运行且无报错（看输出的时间戳/字节数）；③ 重新 build 并 flash 了。最常见是忘记 flash。

**Q：脚本报「缺少源图」？**
9 张图没凑齐，或文件名对不上。注意是 `app (1).png` 这种带空格和括号的格式，不是 `app1.png`。大小写和空格都要一致。

**Q：图标变形了？**
源图不是正方形，被强制拉伸到 64×64 了。请先把源图裁成正方形再跑脚本。

**Q：图标边缘有黑框/白边？**
源图的背景没抠透明。PNG 里非图标区域要设为 alpha=0（完全透明），不要留白底或黑底。

**Q：图标看起来像素化/模糊？**
板端图标固定按 64×64 存储，运行时按缩放绘制。源图请提供 ≥128×128 的清晰图，让缩放到 64×64 时有足够细节；太小（如 32×32）放大会糊。

**Q：预览图里的图标顺序和我想的不一样？**
预览按行排列：`app (1)~(3)` 第一行、`app (4)~(6)` 第二行、`app (7)~(9)` 第三行。九宫格绘制顺序与此一致，对照检查文件名是否放错。

## 四、实现原理（备查）

- 脚本把每张 PNG 缩放到 64×64，RGB888 → RGB565，alpha 量化到 16 级（17..255），按行优先压成 RLE（`run` 不跨行，`len` 1..128）。透明 run 只写 1 字节，不透明 run 写 4 字节（1 头 + 2 色 + 1 alpha）。
- 9 张图标打成一个 `APPI` 容器：16 字节 header（`magic/version/count/size`）+ 9×8 字节索引表（每图标 `dataOff/dataLen`）+ 各图标 RLE payload。9 张共约 68 KiB。
- 整个 bin 以 C 数组 `appsIconsBin[]` 写进 `apps_icons.cpp`，`const` 编入 Flash rodata（走 XIP），**不占 PSRAM**。
- 板端 `AppsIcons.h` 的 `drawIconScaled()` 按索引找到图标数据，逐 run 解码、按 alpha 混合到 framebuffer；按住缩放时目标像素去重，避免 alpha 重复叠加。详细设计见应用中心相关提交记录。
