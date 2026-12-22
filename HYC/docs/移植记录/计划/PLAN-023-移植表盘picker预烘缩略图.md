# PLAN-023：移植表盘 picker 预烘缩略图（RGB565 进 bank + XIP 直读）

状态：实施中（代码已落地，待用户重烘 bank + 本地 build/模拟器验收）
最后更新：2026-12-22

## 0. 背景

PLAN-021 曾把 picker 轮播里移植盘（`F_MN0+`）的缩略图改为**只显示名称 + 选盘环**（记忆 685c5210），根因是：picker 的缩放变换下，bank 素材是全幅 466² 且 `fig_image_draw_*` 逐像素点采样，多款同时在屏 → 每帧重采样成本高、掉帧。既有 `fig__dial_art.c` 的运行时烘焙缩略图（`s_thumb[]`，280² RGB888，draw-once 到离屏再降采样）只在 live 盘过渡里用，picker 里因 `fi>=F_MN0` 直接 `continue` 走名字，已不生效。

本次改用**离线预烘**：把 9 张表盘截图烘成 **280×280 RGB565 圆角盘**并入 `dial_bank.bin`，picker 静止时对 1:1 的缩略图走**新加的 RGB565 identity 行快路径** blit。零 PSRAM（板端 flash XIP 直读）、零运行时烘焙、无缩放重采样。

## 1. 关键决策（对齐用户确认）

- **格式 RGB565**，不是 RGB888：转换（565→888 展开）算术本身可忽略；真瓶颈是逐像素浮点变换 + 边界判断。给 `fig_image_draw_rgb565` 补 `identity && opaque` 的**逐行展开**快路径后，565 比 888 少读 1/3 flash 字节（XIP/cache miss 是主成本）、bank 占用砍半（9×280²×2 ≈ 1.33 MB vs 888 的 2.0 MB）。
- **尺寸 280²**：picker 静止 `k=0.6`，选盘环内径对应直径 ≈ 2×233×0.6 ≈ 280。1:1 才能走快路径（非 identity 的过渡/放大飞行回退名字）。
- **进 `dial_bank.bin`**：HOST 唯一现成资产通路是 `_seed_flash_dir()` 把 repo 的 `dial_bank.bin` 复制成 `~/.figos/sim/flash/assets_1.bin`，板端走 `EMBED_FILES`。复用同一文件即两端都通，无需新增分区/嵌入/seed 管线。
- **圆角**：截图是整屏方形（白/杂四角），预烘时按半径裁圆，角置 0（近黑）——叠在 picker 深底上即读作圆盘，保持 opaque 走快路径（不需 alpha）。

## 2. 改动清单

| 文件 | 改动 |
|---|---|
| `components/figos/core/image.c` | `fig_image_draw_rgb565` 新增 `opaque && identity` 逐行 565→888 展开快路径（无 FIG_X/FIG_Y、无逐像素边界），结构对齐已有的 rgb888 memcpy 分支。 |
| `components/figos/sys/fig_dial_art.c` | 枚举加 `E_THUMB_0..E_THUMB_8`（ids 17..25，`E_COUNT`→26）；`bank_init` 放宽为「接受 ≤E_COUNT 条目的 bank」并对缺失条目置零（旧 bank 不重烘也不会让 art 盘整体失效，缩略图缺失则回退名字）；新增 `fig__dial_art_thumb_for(face_code, &side)`（板端 XIP 指针 / HOST 从 assets_1 拷贝，均缓存于 `s_blob`，由 `fig__dial_art_release` 释放）；顶部 `#include "face_thumbs_map.h"`。 |
| `components/figos/include/fig_dial_art.h` | 声明 `fig__dial_art_thumb_for`。 |
| `components/figos/sys/face.c` | picker 分支（`fi>=F_MN0`）：取到缩略图且 `f` 为 identity 且 `kk<=0.70` 时，以 `FIG_XF_ID` + 整数坐标 1:1 `fig_image_draw_rgb565` blit（选盘环已在其前绘制，同心），否则回退名称。 |
| `tools/gen_dial_assets.py` | 加 `T_RGB565`、`THUMB0=17`、`ENTRY_COUNT=26`、`THUMB_FACES`/`THUMB_S`/`THUMB_DIR`；新增 `bake_thumb()`（PNG→280² RGB565 圆角小端）与 `write_thumb_map()`；`main()` 追加 9 条 thumb 条目并产出 `face_thumbs_map.h`。 |
| `components/figos/sys/face_thumbs_map.h` | 生成物（本次先手写字面版，保证不重烘也能编译；重跑脚本会覆盖为同源内容）。映射 picker face code → 缩略图序数。 |

映射（picker 上架顺序 = `offered()` 非 hidden 的 `F_MN0+`）：`mn0→1.png、mn4→2、mn5→3、mn7→4、mn10→5、mn11→6、mn12→7、mn13→8、mn14→9`。

## 3. 落地点与安全性

- 快路径条件严格：`f->k==1 && tx==0 && ty==0 && floorf(x)==x && floorf(y)==y && alpha>=0.996`。picker 静止满足；过渡/放大飞行不满足 → 回退名字（既有行为），无视觉突兀。
- 板端 `s_blob[E_THUMB_*]` 是 flash XIP 指针，`fig__dial_art_release` 只在 HOST/CrowPanel 才 `free`（既有守卫），绝不 free flash 指针。
- 非 466 面板（CrowPanel 240）：`fig__dial_art_thumb_for` 编译期 `#if FIG_W==FIG_REF_W` 直接返回 NULL → 名字，无改动风险。
- 优雅降级：不重烘 bank 时，旧 17 条目 bank 仍被 `bank_init` 接受，thumb 条目 size=0 → getter 返回 NULL → picker 维持"名字"，零回归。

## 4. 用户须做的构建步骤（本助手不编译/不烧录/不跑模拟器）

1. 确认 `res/缩略图/1.png … 9.png` 就位（8-bit RGB 或 RGBA、非隔行 PNG；模拟器 sim-shot 产出的 `.png` 即符合）。
2. **重烘 bank**：`python tools/gen_dial_assets.py`（会重写 `dial_bank.bin` 并刷新 `face_thumbs_map.h`；记忆 32cae9a4：改生成器不重烘不生效）。
3. 模拟器验收：`bin/figos sim`（`_seed_flash_dir` 会在 `dial_bank.bin` 变新时自动刷新 `assets_1.bin`），进 picker 看 9 款移植盘是否显示圆形缩略图、滑动是否平滑。
4. 板端：`idf.py build/flash`。

## 5. 验收标准

- picker 静止：9 款上架移植盘显示各自烘焙圆盘缩略图（非文字），与选盘环同心。
- 滑动/切换：无掉帧（对照 `$MEM` 与帧率；快路径应无整屏重采样）。
- 过渡飞行/放大选中：可短暂显示名字或缩略图，无残影、无错位。
- 未重烘 bank 时：回退文字、art 盘不受影响（零回归）。

## 6. 记录

- 2026-12-22：方案与代码落地（image.c 565 快路径、fig_dial_art 枚举/宽松 bank_init/getter、face.c picker 分支、gen_dial_assets 烘焙 + 映射头、手写 face_thumbs_map.h）。未编译、未烧录、未重烘、未提交。待用户执行 §4 后回报验收。
- 2026-12-22：重烘 bank（`dial_bank.bin` 6,212,668 B / 26 条目，9 张 280² RGB565 缩略图 type=6）。修复模拟器不显示：HOST 模拟 `assets_1` 写死 5 MiB < 6.21 MB bank，尾部缩略图越界读不到 → part.c 抬到 9 MiB（纯 HOST 常量，板端走 ELF 不受影响）。
- 2026-12-22：**模拟器验收通过，实机 $MEM 健康**（halo 常驻态）：`psram free=1,278,908 / largest=1,179,648 / minEver=1,276,648`（≈1.25 MB，与 PLAN-022 阶段 1 XIP 后水位一致，证实 9 张缩略图板端 XIP 直读、零 PSRAM 增量）；`int8 minEver=39,976`（≈39.0 KiB，§1.1 目标 40 KiB 边缘，系 halo 常驻既有水位、非本次引入——缩略图不占内部 RAM）、`intDMA minEver=32,236`（31.5 KiB ≥ 24 KiB 达标）。用户确认外观 OK，令提交。
