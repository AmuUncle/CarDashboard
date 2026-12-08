# 如何更换巡航仪表背景图

巡航页的背景是一张编进固件的静态图片（RGB565 裸数组）。换图**不需要改任何 C/C++ 代码**，只要替换图片 → 跑一个脚本 → 重新编译烧录。

相关文件：

| 文件 | 作用 | 要不要手动改 |
|---|---|---|
| `res/background.png` | **源图**，你以后换的就是这个文件 | ✅ 换图覆盖它 |
| `res/warning_ring_full_scene_edge_20pct_w30.png` | **超速素材**（整张场景图，红环已烘焙；任意尺寸自动裁到 466） | ✅ 想换红环效果才覆盖它，或改脚本 `DEFAULT_GLOW` |
| `tools/cruise_bg.py` | 生成脚本（一次出正常 + 超速两张 RGB565 数组） | ❌ 不用动 |
| `main/app/resources/cruise_bg.h/.cpp` | 正常背景（namespace `CruiseBg`） | ❌ 脚本生成，手改无效 |
| `main/app/resources/cruise_bg_over.h/.cpp` | 超速背景（红环预合成，namespace `CruiseBgOver`） | ❌ 脚本生成，手改无效 |
| `src/pages/NavigationPage.h` | 绘制代码，按 `over` 选 `CruiseBg`/`CruiseBgOver` 贴图 | ❌ 已接好，不用动 |

---

## 一、准备图片

要求：

- **推荐 466 × 466 像素**（和圆形屏一致）。其他尺寸也行——脚本会自动**等比缩放 + 居中裁切**到 466×466（cover 模式，不拉伸变形），例如 1000×1000 的图直接丢进去就能用。小图放大会发糊，尽量用 ≥466 的方图。
- 格式：PNG / JPEG 等 Pillow 能读的常见格式都行（实测 JPEG 可用）。若有透明通道（RGBA），**必须完全不透明**（alpha 全 255）；JPEG 本身无 alpha，无需担心。半透明图片脚本会提示，建议先用图像工具合成到黑底。
- 深色底图效果最好：车速数字是白色，画在图的上半部（亮度 11–19 的暗区）；道路名/预警行自带深色胶囊底。
- 图片里**自带车辆和车道**时效果最佳——固件不再额外画几何车模/车道，只叠加数据文字。
- **超速素材支持两种格式**（脚本自动识别）：
  - **整张场景图**（RGB / 完全不透明，推荐）：红环已烘焙进画面，直接裁到 466 使用；当前默认 `warning_ring_full_scene_edge_20pct_w30.png` 就是这种。做新素材时请先复制原背景，再在图上叠加红环导出 PNG，**不要带透明通道**。
  - **独立环贴图**（RGBA 含半透明，兼容旧素材）：脚本按 alpha 把环合成到背景上。旧的 `red_edge_glow_466_outer_hd_30pct_w10.png` 走这条路。

## 二、替换步骤

### 1. 覆盖源图

把你准备好的图片改名成 `background.png`，覆盖到：

```
MotoNav-1.75C-IDF/res/background.png
```

### 2. 运行生成脚本

在项目根目录 `MotoNav-1.75C-IDF/` 下打开终端，执行：

```bash
python tools/cruise_bg.py
```

第一次运行需要 Pillow，没有就先装：

```bash
python -m pip install pillow
```

成功时输出类似：

```
背景: ...\res\background.png
超速素材: ...\res\warning_ring_full_scene_edge_20pct_w30.png（整图直用）
尺寸: 466x466  每张 217156 像素 / 424.1 KiB（RGB565）
已生成 cruise_bg.{h,cpp}      正常背景
已生成 cruise_bg_over.{h,cpp} 超速背景（红环预合成）
下一步: 重新编译并烧录固件（脚本不会自动编译）
```

脚本一次生成**两张**背景：正常 + 超速（红环已预先合成进去）。超速时固件直接贴第二张，不在运行时做混合计算。超速素材缺失脚本会报错退出，不会生成不同步的半成品。

如果临时想用别的图片试效果（不改 `res/background.png`），可以带路径参数：

```bash
python tools/cruise_bg.py res\background2.jpeg
```

想连红环素材也临时替换，传第二个参数：

```bash
python tools/cruise_bg.py res\background2.jpeg res\我的超速场景图.png
```

### 3. 重新编译烧录

```bash
idf.py build
idf.py -p COM3 flash monitor
```

- 脚本**不会自动编译**，必须自己 build + flash。
- 只是换了图片内容，`cruise_bg.cpp` 已参与编译，**增量编译即可**，不需要 `fullclean`。（除非你改了 CMakeLists 或分区表，那才需要 fullclean。）

## 三、常见问题

**Q：换了图但屏幕上还是旧图？**
确认三步都做了：① 图片确实覆盖了 `res/background.png`；② 脚本重新运行且无报错（看时间戳/输出）；③ 重新 build 并 flash 了。最常见是忘记 flash。

**Q：脚本报「找不到源图」？**
图片没放到 `res/background.png`，或路径不对。也可以直接把完整路径传给脚本。

**Q：图片不是 466×466 怎么办？**
不用管，脚本会提示「已等比缩放并居中裁切到 466x466」然后正常生成。等比缩放保证不变形，居中裁切保证铺满圆屏。若原图是长方形，左右（或上下）会被裁掉一部分——主体在中间的图最合适。

**Q：提示图片含半透明像素？**
脚本直接丢弃 alpha（不预乘），半透明处会偏亮。用图像工具把图片合成到黑底，导出完全不透明的 PNG。

**Q：编译变慢？**
`cruise_bg.cpp` 约 1.8 MB 源码（21 万个初始化值），是独立编译单元，只影响首次/改动后的编译，属正常现象。

**Q：想换回原来那种纯色/代码画的仪表？**
把 `drawCruiseDashboard()` 里 `draw16bitRGBBitmap(...)` 那行改回 `gfx->fillScreen(C_BLACK);` 即可，这是唯一的耦合点。

## 四、实现原理（备查）

- 脚本把 PNG 每个像素的 RGB888 按 `(r&0xF8)<<8 | (g&0xFC)<<3 | b>>3` 压成 RGB565，按行优先写成 `uint16_t` 数组。
- 数组是 `const`，编进 Flash 的 rodata（走 XIP），**不占 PSRAM**；约 424 KiB，app0 有 31.875 MiB，余量充足。
- 巡航页每帧先 `gfx->draw16bitRGBBitmap(0,0,over ? CruiseBgOver::pixels : CruiseBg::pixels,466,466)` 整屏贴图（等价全清 + 内容）；超速时贴预合成红环的那张，否则贴正常背景。再叠加车速、限速牌、道路名、预警等数据。没有解码开销，也没有局部擦除。
- 详细设计见 `docs/plans/PLAN-035-cruise-background-image.md`。
