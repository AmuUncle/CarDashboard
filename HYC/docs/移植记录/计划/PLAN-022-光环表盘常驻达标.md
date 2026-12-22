# PLAN-022 光环表盘常驻达标（art 盘 XIP 直读 + 移动件）

状态：实施中（阶段 1/2 已实机验收；阶段 3/4 未开始）
验收：否
最后更新：2026-12-22
前置依赖：PLAN-018（资源库内嵌固件：bank 已 embed 进 app 镜像，本方案的前提）、PLAN-020（内存健康达标与归属实测）、PLAN-021（移植表盘显示与性能优化：经典盘保留帧移动件的先例与坑）
参考（只读对照）：`MotoNav-1.75C-IDF`（同级目录，源固件；证明「更多表盘 + 语音」可以共存）

---

## 0. 背景与调查结论

光环表盘（mn11 / `F_MN11` / `FIG_DIAL_ART_HALO`）被用户定为**常驻主表盘**。实机在烧录「boot 预热 fst + 删 dog + `thumbs_release` 缓解」后，光环**能显示**，但同态 `$MEM` 报危险值：

```text
> $MEM
@OK MEM psram free=55584 total=6881280 largest=3008 minEver=55584
```

即光环 blob（~1.09 MB）+ MultiNet 常驻（~2.9 MB）之后，PSRAM 只剩 **54 KB、最大连续块 3 KB**——是「贴地显示」，语音开 app / 切盘 / HTTPS 都可能分配失败。（详见 PLAN-021 §9、内存记录.md 第十三次采样。）

**关键调查（对照 MotoNav，纠正了一个误判）：**

1. **语音不是差别。** MotoNav 的 MultiNet7 同样开机常驻（`main/app/src/voice/sr_engine.c` 的 `sr_engine_init` 里 `s_mn->create`，且特意放在 AFE 之前用最新鲜的内部 RAM）。故「卸载 MultiNet 腾 2.9 MB」这条路线**否决**。
2. **真正差别在素材存放与像素格式：**

   | | MotoNav | HYC/figOS |
   |---|---|---|
   | 表盘素材 | `const uint16_t coldPlate[466*466]`（RGB565）**编译进固件、XIP 从 flash 就地读**，PSRAM 增量≈0 | `dial_bank.bin`（3.34 MB）已 `EMBED_FILES` 进 app 镜像在 flash，但 `fig__dial_art.c:load_entry` 又 `heap_caps_malloc(MALLOC_CAP_SPIRAM)` 整块拷进 PSRAM `s_blob` → 每款 art 盘白占 ~0.5–1.3 MB |
   | 像素格式 | 全链路 RGB565 | 生成器 `tools/gen_dial_assets.py` 把源固件 565 展宽成 RGB888（×1.5） |
   | 帧缓冲 | GFX_Library 行/局部缓冲直推 565 面板 | 全屏 RGB888 fb，发送时逐像素 888→565 转换（`core/gfx.c:send_frame` 的 `conv`，实测 15.9 ms/帧，是 19.7 fps 慢帧主因） |

3. **已核实的落点安全性**：`fig_dial_art.c` 里 `s_blob` 的全部消费点（line 197/205/240/247/248/339/392）**只读不写**（当图像源/查表），故把 `s_blob` 指向 flash XIP 常量安全。

> 关联记忆：`b5684810`「移植 art 表盘应对齐 MotoNav：从 flash XIP 直读而非拷进 PSRAM」。

---

## 1. 目标

让光环作为**常驻表盘**时：

- PSRAM 不再贴地：`psram free` 回到 ~1.2 MB 级、`largest` 回到 ~1 MB 级（不再 3 KB）。
- 显示正常，且常驻光环时「唤醒 + 下命令开 app」不再崩。
- 尽量顺带改善 19.7 fps 每帧整屏重绘。
- **不碰语音架构**。

---

## 2. 阶段表

| 阶段 | 内容 | 文件 | 状态 |
|---|---|---|---|
| 1 | art 盘从 flash XIP 直读，不再拷进 PSRAM（内存核心） | `fig_dial_art.c` | ✅ 已验收（free 回到 1.27 MB） |
| 2 | 光环静态仍每帧整屏重画：根因＝`halo_draw` 的 `if (gfx_probing()) return;` 让 probe 少哈希指针/弧/文字 → 两趟哈希永不相等 → 未变帧永不跳过 | `fig_dial_art.c` | ✅ 已验收（静止 296 帧全跳过、0 frames drawn、59 loops/s） |
| 3 | （可选）art 盘动态小块声明为移动件，仿经典盘 | `face.c`、`home.c`、`fig_dial_art.c` | 未开始 |
| 4 | （后置）bank 的 plate 从 RGB888 改回 RGB565 | `gen_dial_assets.py`、`fig_dial_art.c` | 未开始 |

---

## 3. 各阶段详细改动点

### 阶段 1（核心，先做）：art 盘 XIP 直读

文件：`components/figos/sys/fig_dial_art.c`

1. **`load_entry`（line 95–116）**：板子路径（非 `HOST`、非 `FIG_BOARD_CROWPANEL`）里，去掉 `heap_caps_malloc(MALLOC_CAP_SPIRAM)` + `bank_read` 的 memcpy，改为直接令 `s_blob[id] = (uint8_t *)(dial_bank_start + e->off)`（指向 app 镜像里的 flash 常量）。`HOST`/`CROWPANEL` 保持原样（从 `assets_1` 分区读进 RAM）。
2. **`fig__dial_art_release`（line 117–123）**：`free(s_blob[i])` 必须**只在 `HOST`/`CROWPANEL` 下**执行；板子路径的 `s_blob` 是借来的 flash 指针，free 会崩，只置 `s_blob[i]=NULL`。用与 load 同一组 `#if` 守卫。
3. **临时缓冲不动**：`s_halo_lut`（6 KB）、`thumb_bake` 的 `big`（帧缓冲尺寸）仍走 PSRAM。

- **效果**：halo/driver/summer 三款的 blob 占用全部归零，光环常驻后 PSRAM 回到 idle 水位。
- **风险 & 对策**：
  - 每帧从 flash 读底图比 PSRAM 慢 → 静态时靠未变帧探测不重画（阶段 2），只在车速变化时读一次。
  - 跨核并发访存（core1 语音等）→ 由 ESP-IDF flash guard 串行，MotoNav 同架构已验证。
  - 边界：仅 32 MB 板（bank 已 embed）；`HOST`/模拟器/CrowPanel 逻辑不变。

### 阶段 2：治光环静态时仍每帧整屏重绘（代码已落地）

文件：`components/figos/sys/fig_dial_art.c`（实际根因不在 face.c，而在 halo_draw 自身）

- **诊断结论**：静止（车速稳定、分钟不变）时日志仍每帧 `full ~54 ms`、从未出现 `unchanged, skipped`。逐一排除：`art_speed` 返回整数车速、`halo_lut` 仅在 hue 变时重建，均非每帧哈希源；`fig_image_draw_rgb888` 只按 token 哈希（token=800 恒定）。真正的坑在 `halo_draw`：算完全屏底图 blit 后、画红色弧/指针/速度读数/时钟**之前**，写了 `if (gfx_probing()) return;`。
- **根因**：OS 每帧先跑一趟廉价的 **hash probe**（`gfx_probe_begin/end`，`same = !hz_dirty && panel_valid && hz == panel_hash` 才跳过整帧，见 `core/gfx.c:484-536`）。声明式 gfx 调用（`fig_image_draw_rgb888`/`art_arc`/`art_needle`/`fig_text*`）在 probe 期自动跳像素、只把 token/参数并入哈希；只有裸写 fb 的扫描带绘制 + `gfx_touch` 才必须被 probe 跳过。`halo_draw` 提前 return 使 **probe 趟只哈希了底图 token**，整帧趟却又哈希了弧/指针/文字 → 两趟哈希集合不同、`hz` 永远 ≠ `panel_hash` → probe 永远判「变了」 → 每帧整屏重画 ~53 ms（对照 `driver_draw`/`summer_draw` 无此提前 return，写法正确）。
- **修复**：把 `if (gfx_probing()) return;` 改为 `if (!gfx_probing()) { …扫描带绘制… gfx_touch… }`——只圈住裸 fb 绘制与全损标记，让底图 blit、红弧、指针、读数、时钟在 probe 与整帧两趟都参与同一套哈希。静止时两趟哈希相等 → 未变帧跳过命中 → 光环静态成本降到 ~0.4 ms/帧，仅车速或分钟变化时才重画。

### 阶段 3（可选）：art 盘移动件

- 仿经典盘 `fig__face_draw_moving`（line 1518–1526）/`fig__face_moving_boxes`（line 1528–1532）扩一个 art 分支，只把**指针 + 速度读数**这类小块声明为移动件。
- 注意：光环**彩色扫掠区随速度变化、面积大**，不适合当小 box；静止时靠阶段 2 的 A 跳过即可。

### 阶段 4（后置）：bank plate 改 RGB565

- 生成器把 plate 存回 565（省一半 flash + XIP 带宽）；`fig_dial_art.c` 画进 888 fb 时加一道 565→888 展开（因只画一次，可忽略）。收益边际、动生成器，排在稳定常驻达标之后。

---

## 4. 验收标准

- **阶段 1（已达成 2026-12-22）**：光环常驻下实测 `$MEM` `psram free=1,295,712 (~1.27 MB)、largest=1,179,648 (~1.13 MB)、minEver=1,291,952`，四款 art 盘显示均正常、无花屏。达标。
- **阶段 2（已达成 2026-12-22）**：静止态实测 `59.0 loops/s、0.0 frames drawn/s（296 unchanged, skipped）、loop 3.2 ms`，drawing 从 ~54 ms 降到 0。光环静态不再重画，达标。
- **阶段 3**（若做）：车速变化时只重画/发送小块，观感流畅无残影；切屏回归正常。
- 每阶段均需 `idf.py fullclean; idf.py -p COM3 flash monitor` 后实机验收（遵守「助手只写码、用户编译烧录验证」）。

---

## 5. 记录

- 2026-12-22：**建档**。定稿方案：否决「卸载 MultiNet」（MotoNav 证据显示语音非瓶颈）；确立「对齐 MotoNav——art 盘 flash XIP 直读（阶段 1）+ 未变帧跳过/移动件（阶段 2/3）」为主线。已核实 `s_blob` 全只读、bank 已 embed flash。前置实测（光环常驻 free 54 KB）登记于 PLAN-021 §9 与内存记录.md 第十三次采样。未落代码。

- 2026-12-22：**阶段 1 代码落地**（`components/figos/sys/fig_dial_art.c`）。`load_entry` 重构为 `#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)` 互斥结构：板子路径直接 `s_blob[id] = (uint8_t *)(dial_bank_start + e->off)`（XIP 就地读，不 malloc/memcpy/CRC），`#else` 保留 HOST/CrowPanel 的分区拷贝 + CRC 校验，无死代码。`fig__dial_art_release` 把 `free(s_blob[i])` 用 `#if defined(HOST)||defined(FIG_BOARD_CROWPANEL)` 守卫（板子路径只置 NULL，不 free flash 指针）。静态安全核验：① `s_blob` 全部消费点只读（`fig_image_draw_rgb888` 走 memcpy/逐字节，E_HALO_GUIDE/HUES/SUMMER 逐字节，E_HALO_CHORDS 的 `int16*` 转换后 `(void)q` 从不解引用）→ 条目对齐无关；② 生成器文档声明 blob 4 字节对齐，双保险；③ `bank_init` 已校验 `off+size≤bank_size`，指针必在 embed 区内。副作用（正向）：选盘不再 ~1MB memcpy，PLAN-021 的选盘卡顿一并消失。未编译、未烧录，待用户 `idf.py fullclean; idf.py -p COM3 flash monitor` 后回报光环常驻态 `$MEM`（预期 free 回到 ~1.2 MB、largest ~1 MB）再进阶段 2。

- 2026-12-22：**阶段 1 实机验收通过**。用户烧录后回报：四款 art 盘（光环/夏日/司机/机器人）均正常显示、无花屏；光环常驻态 `$MEM` `psram free=1,295,712 / total=6,881,280 / largest=1,179,648 / minEver=1,291,952`（int8 free=109,215 minEver=7,748；intDMA free=101,475 minEver=8）。对比贴地态（第十三次：free 55,584 / largest 3,008）→ PSRAM 从 54 KB 恢复到 ~1.27 MB，阶段 1 目标达成。已登记内存记录.md 第十四次采样。遗留：intDMA minEver=8（独立启动谷底，非本次引入）。

- 2026-12-22：**阶段 2 代码落地**（`components/figos/sys/fig_dial_art.c` 的 `halo_draw`）。用户回报四款盘 drawing 仍 ~54 ms（`probe 0.4; full 54.4`），静态也一直在刷。定位根因：`halo_draw` 的 `if (gfx_probing()) return;` 位于画弧/指针/文字之前，使 hash probe 只哈希底图 token、而整帧趟又额外哈希了弧/指针/文字 → 两趟哈希永不一致 → `gfx_probe_end` 永判「变了」→ 每帧整屏重画（`driver_draw` 无此提前 return，故写法正确）。修复：改为 `if (!gfx_probing()) { 扫描带绘制 + gfx_touch }`，只圈住裸 fb 写入，声明式元素在 probe/整帧两趟均参与同一套哈希。未编译、未烧录；待用户回报静止态日志（预期 `unchanged, skipped`、drawing 降到亚毫秒）后登记。若车速实时抖动导致仍重画，属正常（盘要反映车速）。

- 2026-12-22：**阶段 2 实机验收通过**。用户烧录后静止态日志 `59.0 loops/s、0.0 frames drawn/s（296 unchanged, skipped）、loop 3.2 ms`——未变帧跳过命中，drawing 从 ~54 ms 降到 0，光环静态不再重画，阶段 2 目标达成。同态 `$MEM` `psram free=782,840 / largest=589,824 / minEver=773,052`（比阶段 1 快照少 ~513 KB，非 probe 修复引入—该修复不分配内存；疑快照时开着巡航 app/缩略图，待确认）。登记内存记录.md 第十五次采样。遗留：真·驾驶时车速逐帧变仍会整帧重画（~54 ms，XIP 现读底图）——若需再治，下一杆是烘冷底图进 PSRAM 或阶段 4 plate 改 RGB565（读量减半）。
