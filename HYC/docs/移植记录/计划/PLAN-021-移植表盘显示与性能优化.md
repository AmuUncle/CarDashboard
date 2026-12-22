# PLAN-021 移植表盘显示与性能优化

状态：进行中（第一步「经典表盘 mn0 保留帧移动件」实机验收通过——用户确认「这个表盘可以了」；第二步「数字表盘 mn1 烘焙底板」代码已落地，待编译+实机验收）  
验收：mn0 通过；mn1 待验  
最后更新：2026-12-21  
前置依赖：PLAN-016（表盘注册骨架）、PLAN-017（六款 1:1 还原，§6 已记录 mn1/mn2 秒弧量化的同一坑）、PLAN-018（资源内嵌）、PLAN-020（内存达标后 PSRAM 余量 4,147 KB，烘焙底板/移动件方案的前提已具备）  
参考（只读对照）：
- `components/figos/sys/face_classic.c` / `face_classic.h`（经典表盘本体，已烘焙 `s_base`）
- `components/figos/sys/face.c`（`draw_face` / `draw_mn_dial` / `mn_classic` / `mn_classic_time` / `fig__face_draw`）
- `components/figos/sys/home.c`（`FIG_SCREEN_FACE`、翻页弹簧 `P.pos/P.zoom/P.bounce`）
- `components/figos/core/image.c`（`image_clip` 读 `gfx__frame_clip_px`：retained 框内 blit 只拷框内）
- `components/figos/core/gfx.c`（`slow frame` 打点、`gfx_probe_worth`/`gfx_retain_ok`）
- `components/figos/sys/nav.c`（`.draw_moving`/`.moving_boxes` 接线：`fig__nav_moving_boxes` 的 `T.k==T_NONE` 门、`still_only` 时不跑 `draw_moving`）
- `components/figos/sys/os.c`（retained 帧路径：still 探测→逐框 `gfx_frame_clip(box); draw_all();`→只发框）

> 用户口径（2026-12-21）：新任务——移植的六款表盘细节优化，主要**显示**与**性能**。首个实测对象是经典表盘 mn0。

---

## 1. 问题（实测）

经典表盘 mn0 实机持续 `slow frame`（约 20 fps）：

```
W gfx: slow frame: drawing 42.7 ms, of it 0 glyphs rasterised in 0.0 ms; face 42.4 k1.00; over 0.0; | full 42.7;
```

- `face 42.4` —— 42 ms 全在 face 屏自己的 `.draw` 段（`nav_prof` 打点）。
- `over 0.0`、`0 glyphs` —— 不是弹层、不是文字光栅化。
- 时间戳间隔 ~48–53 ms → 整界面被拖到 ~20 fps，触摸反馈/通知一并掉帧。

## 2. 根因

`face_classic.c` 已把静态底板（双环、60 刻度、四数字、品牌铭牌）烘焙进 PSRAM 的 `s_base`（`dc_render_base()` 只画一次）。但：

1. **`mn_classic_time()` 用单调时间算出连续浮点秒**（扫秒针），`second` 每帧都变 → 指针每帧重画 → 帧哈希每帧变。
2. `fig__classic_draw()` 一进来就 `fig_image_draw_rgb888(f, s_base, FIG_W, FIG_H, 0, 0, a, 401)` —— **整屏 466×466 RGB888（651 KB）PSRAM→PSRAM blit，每帧一次**。底板 blit 又 `gfx_touch` 整屏 → 面板还整屏发一次。
3. 帧哈希每帧变 → `gfx_probe_worth()` 的「未变帧跳过」失效 → 每帧走完整 651 KB blit + 整屏发送。

42 ms ≈ 一次整屏 651 KB 拷贝（读+写 1.3 MB / ~31 MB/s PSRAM 有效带宽），指针的矢量填充只几千像素可忽略。**本质是「为动一根秒针，每帧把静止底板整张重刷、整个重发」。**

对照：PLAN-017 §6 记录 mn1/mn2 是同一个坑（连续秒 → 每帧全屏），当时选了「秒弧量化 1/4 s」规避；且当时 PSRAM 仅剩 276 KB，明确写了「预烘焙底板不可行」。现在 PLAN-020 后余量充足，且 mn0 本就有 `s_base`，可走 figOS 原生的**保留帧移动件**——既保平滑扫秒，又只刷指针框。

## 3. 方案（用户选定 A：保留帧移动件）

把指针从 `.draw` 移到 face 屏的 `.draw_moving`，底板留在 `.draw`。face 屏声明指针的 `.moving_boxes`。命中条件（face 合拢静止、无转场）下，OS 每帧：

- **still 探测**（`fig__nav_still_only=true`，只跑 `.draw`，不跑 `.draw_moving`）哈希纯底板 → 底板恒定 → 判定可保留。
- **retained 路径**：对指针框 `gfx_frame_clip(box); draw_all();` —— 底板 blit 经 `image_clip` 只拷框内（顺带抹掉旧指针），再 `.draw_moving` 画新指针；只发框，面板保留其余。

每帧 blit+发送从 651 KB 整屏降到指针框（`R=168` → 337×337 ≈ 108K px，约 323 KB，~1.8–2×↓）。其余五款表盘无移动件（`fig__face_moving_boxes` 返回 0），保持整屏绘制 + 未变帧跳过的原行为，**不受影响**。

关键取舍：
- **指针框用单一 `moving_box`**（覆盖三针最大扫掠半径），而非逐针多框——逐针对角时包围盒未必更小、且多次 `draw_all` 有固定开销；单框可预测、稳定。
- 命中不了保留（如有 ongoing activity 的秒级 ring 改了 still 哈希）时，退化为「底板 + 指针」整帧，与改动前等量，**无回归**。

## 4. 实施（代码已落地）

| # | 文件 | 改动 |
|---|---|---|
| 1 | `face_classic.h` | `fig__classic_draw(...)` 增 `bool hands` 形参；新增 `fig__classic_draw_moving(...)`、`fig__classic_moving_box(int box[4])` |
| 2 | `face_classic.c` | 拆 `fig__classic_draw`：`hands=false` 只画底板（`white`/`grey`，去掉不再用的 `red`）；指针段移入新 `fig__classic_draw_moving`；新增 `fig__classic_moving_box`（`R=168` 的屏像素框） |
| 3 | `face.c` | `mn_classic` 增 `hands` 形参透传；`draw_mn_dial` 的 `F_MN0` 传 `!s_classic_mv`；新增 `static bool s_classic_mv`、`classic_mv_now()`、`fig__face_draw_moving()`、`fig__face_moving_boxes()`；`fig__face_draw` 进入即 `s_classic_mv=false`，仅合拢快路径置 `classic_mv_now()` |
| 4 | `face.h` | 导出 `fig__face_draw_moving`、`fig__face_moving_boxes` |
| 5 | `home.c` | 新增 `face_settled()`（face 页居中且 pager/wake-zoom/bounce/nav 全静止）、`home_draw_moving`、`home_moving_boxes`；`FIG_SCREEN_FACE` 接 `.draw_moving`/`.moving_boxes` |

一致性要点：
- `classic_mv_now()` 与 `fig__face_draw` 快路径条件对齐（`M.mode==0 && zoom>0.999 && editK<0.001 && curFace==F_MN0 && !s_mn_thumb`）——底板（`.draw`）与指针（`.draw_moving`）用同一个门，杜绝指针「既在底板画又在 moving 画」的重复。
- home 的翻页是屏内弹簧（非 nav `T.k`），故 `fig__nav_moving_boxes` 的 `T.k==T_NONE` 门不够，另加 `face_settled()` 门；两者都满足才提供移动件。
- picker 缩略图（`s_mn_thumb`）走 `fig__classic_mini`（本就静态），不参与。

### 4B. 第二步：数字表盘 mn1（烘焙底板）

> ⚠️ **本节已作废**：用户 2026-12-21 后续要求删除数字表盘 mn1（见 §7），`mn_digital`/`mn_digital_bake`/`s_dig_*`/`set_face` 释放均已移除。`gfx_bake_*`（core）作为通用能力保留备用。以下内容仅存档当时的诊断与方案。

**实测（用户 2026-12-21）**：mn1 仍每帧 `slow frame ~46 ms`（`face 46.4 k1.00`、`over 0.0`、`0 glyphs`），且日志时间戳严格 ~250 ms 一跳 = 4 次/秒——即 PLAN-017 的 1/4 s 量化**已生效**（空闲帧靠哈希相同被跳过），但**每次跳变仍是整张矢量重画 46 ms**。

**与经典盘的根本区别**：`mn_digital`（face.c）没有 `s_base` 烘焙，每次跳变把 `mn_bg`（全屏填充）+ 双环 + 品牌铭牌 + 大号 HH:MM + 日期 + 分隔线**从零重画**。且秒弧在 r199–205（靠外圈），其最小外接框 ≈ 整屏——**保留帧移动件省不了 blit 面积**（不像经典盘指针 r158、框 337²）。

**方案（照搬经典盘「烘焙底板 + 每帧 blit」，不拆 moving）**：把数字盘除秒弧外的全部静态部分一次性烘进一块持久 PSRAM（`s_dig_base`，651 KB），按 `(valid, 时, 分, 日)` 为键缓存，约每分钟/跨天才重烘一次；每帧只 `fig_image_draw_rgb888` blit 底板 + 实时画细秒弧。46 ms → ~30 ms（blit ~26 ms + 弧 ~4 ms），落到 40 ms 慢帧阈值线下，警告消失。

| # | 文件 | 改动 |
|---|---|---|
| 6 | `core/gfx.h` | 声明 `gfx_bake_begin(uint8_t *buf)` / `gfx_bake_end()`（离屏烘焙到调用方持久缓冲，区别于与 nav 共用的 `gfx_snap`） |
| 7 | `core/gfx.c` | 实现 `gfx_bake_*`：把全局 `fb` 切到 `buf`，**存/取 `now`（脏框）、`raw/nraw`、`fc`、clip、`hz_hold`**——烘焙只改 `buf`，不污染正在构建的真实帧哈希/脏区 |
| 8 | `face.c` | 新增 `s_dig_base/s_dig_ok/s_dig_key`；新增 `mn_digital_bake()`（`FIG_W==FIG_REF_W` 内，走 `mn_*` 原语烘焙）；重写 `mn_digital()`：合拢静止且已烘 → blit 底板 + 画弧（`return`），否则整张实时渲染（小屏/probe/无 PSRAM/picker/editor/缩略图原样）；token 折入 `s_dig_key` 保证分钟跳变必重哈希；`set_face` 离开 F_MN1 时 `heap_caps_free` 底板 |

关键取舍与正确性：
- **不拆 moving**：秒弧外接框≈整屏，拆了也省不了面积，反增风险；直接 blit 全量底板即可，实现更简。
- **底板内容变但 token 必须变**：`fig_image_draw_rgb888` 只按 `(token,x,y,alpha,w,h,transform)` 哈希、不含像素内容（`image.c:49`）。故 token 折入 `s_dig_key`；且分钟跳变必与秒弧回绕（60→0）同时发生 → 该帧 arc 变 → probe 判「不同」→ 进 live 帧 → 重烘 + 新 token blit → 时间不卡住（`valid`/跨日最坏延迟 250 ms，罕见可接受）。
- **probe 期不烘**：`mn_digital` 仅在 `!gfx_probing()` 时烘，probe 帧走 blit（用上次烘好的 `s_dig_key` token），与 live 帧哈希一致，不产生多余整帧。
- **内存**：底板仅在 mn1 显示时持有，切走即释放，不与其他盘叠加常驻（经典盘 `s_base` 各自独立，峰值 2×651 KB，PSRAM 余量 4,147 KB 内）。
- **仅数字盘生效**：`draw_mn_dial` 的 `F_MN1` 仍只调 `mn_digital`；其余 mn 盘（怀表/极简）本步未动，留 §6。（sport/mn2 已于后续删除，见 §6/§7。）

## 5. 验证清单（待用户实机，逐条回贴）

> 本任务不编译不烧录不跑验证；以下由用户在设备上完成后回贴，按固定规则登记到本文 §7 与 `docs/性能记录.md`（若无则新建），并给出与优化前的对比说明。

1. **帧率**：切到经典表盘 idle，`slow frame` 是否消失 / 显著减少（目标：不再每帧 ~42 ms；底板保留时drawing 应降到指针框量级）。若仍报，贴几行含 `face k1.00` 的完整日志。
2. **扫秒观感**：秒针是否仍是平滑扫针（非跳秒），时分针位置随时间正确。
3. **保留正确性**：指针移动是否干净（无残影/拖尾），底板刻度数字是否稳定不被指针擦到后残留。
4. **切屏回归**：拨到 mn1/mn2/…其余盘与 tile/notes 页，显示无变化、无异常；picker 打开/缩略图正常；经典盘进出 picker、wake 动画期间无闪烁（这些走整帧）。
5. **ongoing 场景**（若有活动 ring 在跑）：确认退化路径无异常。

**数字表盘 mn1（第二步）**：（已作废——mn1 已删除，见 §7）

6. **帧率/警告**：切到 mn1 idle，`slow frame` 是否消失或从每帧降到可接受（目标：每次跳变 < 40 ms，不再有 46 ms 满屏警告）。若仍报，贴含 `face k1.00` 的完整日志。
7. **时间刷新**：盯过一分钟边界，HH:MM 是否**整分即时变**（不卡 250 ms）；跨日日期变、断同步时 `--:-- / NO TIME SYNC` 切换是否即时。
8. **秒弧**：1/4 s 步进观感与优化前一致（本就量化，不应变差）；底板 blit 后秒弧下无残影/无叠影。
9. **切盘释放**：mn1 ↔ 其他盘来回切，无残留闪烁/黑屏（底板释放+重烘）；内存无异常增长（可选，贴 $MEM）。
10. **非466屏/probe**：小屏（若有）与 picker 缩略图/ wake 动画期走整张实时渲染，显示正确。

## 6. 后续（同一任务，待排）

- ~~**数字表盘 mn1**~~：用户 2026-12-21 要求删除，已隐藏（见 §7）。
- **怀表/极简盘（mn4/mn5/mn7）**：同无 `s_base` 烘焙、每帧重画。若后续有帧率需求，可用已保留的 `gfx_bake_*` 把静态底板烘焙+每帧 blit 的模式应用到它们（指针框较小的话也可同时评估保留帧移动件），无需再改核心。（数字盘 mn1 与黑金/mn6、运动/mn2 均已删除，见 §7。）
- ~~**mn2（运动盘）**~~：用户 2026-12-21 要求删除，已隐藏（见 §7）。

## 7. 记录

- 2026-12-21：用户贴经典表盘实机日志（每帧 ~42 ms、face 段占满、~20 fps）。定位为「扫秒连续浮点秒 → 每帧整屏 651 KB `s_base` blit + 整屏发送，未变帧探测失效」。给出 A（保留帧移动件，保扫秒）/ B（量化秒针，牺牲扫秒）两案，用户选 **A**。已实施 §4 五处代码改动。→ **实机验收通过**（用户：「这个表盘可以了」）。
- 2026-12-21：转数字表盘 mn1。用户贴日志仍每 ~250 ms 一次 46 ms 满屏 `slow frame`。定位：1/4 s 量化已使空闲帧跳过，但每次跳变整张矢量重画（无底板）；秒弧外接框≈整屏，保留帧移动件省不了面积。选定「烘焙底板 + 每帧 blit」（不拆 moving）。新增隔离式 `gfx_bake_*`（core/gfx）+ `mn_digital_bake`/重写 `mn_digital`/`set_face` 释放（face.c）。token 折入 key 保分钟即时刷新。未编译未烧录，待 §5 实机验收。
- 2026-12-21：用户要求删除运动表盘 mn2。沿用项目已有约定（mn3 速度当初即如此）：`FACES[]` 里 mn2 标 `hidden`（picker 不再列出、不可选，已存 code="mn2" 自动回退 F_MODULAR），删除 `mn_sport` 函数与 `draw_mn_dial` 的 `case F_MN2`；`voice.c` 的 DIAL_NEXT `order[]` 剔除 "mn2"。枚举 `F_MN2` 与 `draw_face` fallthrough 列表保留（编号稳定，与隐藏的 F_MN3 同样处理）。未编译未烧录。
- 2026-12-21：用户反馈罗马(mn4)/阿拉伯(mn5)表盘缩略图是正方形，希望圆形。定位：`mn_pocket` 起始用 `mn_bg`（`fig_gfx_fill_rect` 整矩形）铺满奶油色 `s->dial` 底板——圆屏上四角被玻璃裁掉看不见（黑底 mn0/mn1 亦因此看着像圆），但 picker 缩略图是叠在深色背景上的小方块，奶油方角露出。修法：`mn_pocket` 的底板改为 `mn_disc(f, a, C, C, R, s->dial)`（半径 233 的圆盘，正好铺满圆玻璃）。实机外观不变；缩略图变圆。罗马/阿拉伯/黑盘(mn6) 共用 `mn_pocket`，三者缩略图一并变圆（mn6 本为深色无可见变化）。`mn_bg` 仍被其余黑底盘使用，未成死代码。未编译未烧录。
- 2026-12-21：用户要求删除黑金表盘 mn6（= `F_MN6`）。沿用删 mn2 的同一约定：`FACES[]` 里 mn6 标 `hidden`；移除 `draw_mn_dial` 的 `case F_MN6`（现走 `default: break;`，与隐藏的 F_MN2/F_MN3/F_MN8 一致）；删除仅 mn6 使用的 `MN_POCKET[2]` 项（数组缩为 `[2]`，注释改为 0..1）；`voice.c` DIAL_NEXT `order[]` 剔除 "mn6"。枚举 `F_MN6` 与 `draw_face` fallthrough 列表保留（编号稳定）。`mn_pocket` 因 mn4/mn5 仍在用而保留。未编译未烧录。
- 2026-12-21：用户要求删除数字表盘 mn1（= `F_MN1`，第二步刚做的烘焙底板优化随之作废）。沿用删 mn2/mn6 同一约定：`FACES[]` 里 mn1 标 `hidden`；移除 `draw_mn_dial` 的 `case F_MN1`；因 `mn_digital` 是这 5 个 static 助手唯一调用者，一并删除 `mn_digital`/`mn_digital_bake` 及孤立的 `mn_arcspan`/`mn_base_rings`/`mn_brand_mark`/`mn_hline`/`mn_text_top`（否则 -Werror 报未引用）；删除静态变量 `s_dig_base/s_dig_ok/s_dig_key` 与 `set_face` 里的释放行；`voice.c` DIAL_NEXT `order[]` 剔除 "mn1"。共删 ~110 行。`mn_ring`/`mn_line`/`mn_text`/`mn_text_mid`（mn_pocket/mn_minimal 仍在用）与 `mn_bg` 保留。core 的 `gfx_bake_*`（非 static，无未引用告警）按 §6 计划保留备用。枚 `F_MN1` 与 `draw_face` fallthrough 保留（编号稳定）。未编译未烧录。
- 2026-12-21：用户问「招财犬(mn9)/光环(mn11)/夏日(mn12)/驾驶(mn13) 四款没缩略图，为什么」。分析：这四款是位图资产盘（走 `fig__dial_art_draw`），其入口有硬门 `if (!identity(f)) placeholder(...)`——picker 缩略图用缩小变换 `g`（kk≈0.6）绘制，非恒等 → 直接画占位图（近黑底 + 盘名 + "ASSETS_1" 小字），看着像空。设计原因：①资产精灵是全 466 固定位图，`fig_image_draw_rgb888` 逐源像素无降采样，缩小贴要扫满 217k 且发花；②`fig__dial_art_load` 一次只缓存一款盘（`s_loaded`），picker 同帧要排多款，无法并存。用户选「预烘小缩略图」。
- 2026-12-21：**实施 art 盘预烘缩略图（运行时惰性一次性烘焙）**。构建期不可行（拨盘是运行时由资产条目+指针+文字拼装，无整盘 PNG 可缩）。方案落在 `fig_dial_art.c`：新增 `#if FIG_W==FIG_REF_W` 段的 `s_thumb[5]`/`s_thumb_tried[5]`、`thumb_alloc`（PSRAM 优先，同 `load_entry` 约定）、`thumb_bake`（`fig__dial_art_load(art)` → `gfx_bake_begin(big466)` 内以恒等变换调 `dog/halo/summer/driver_draw` → `gfx_bake_end` → 盒式降采样 466→280 并对 `r>140` 外圈掩成深色 `0x050505` 圆 → 存 `s_thumb[art]` → `fig__dial_art_release`）、`thumb_blit`（按 `FIG_X(f,C)/FIG_Y(f,C)` 定位，恒等变换 1:1 memcpy 贴，token=`500+art` 固定使未变帧可跳）。改写 `fig__dial_art_draw` 非恒等分支：首次（`!gfx_probing()` 且可用）烘焙一次，静止态（`f->k<=0.70`）blit 小图，否则退回占位图。新增 `fig__dial_art_thumbs_release()`（原型进 `fig_dial_art.h`），`face.c` 的 `fig__face_leave` 调用它（缩略图仅 picker 期需要，离开即释放，避免 940 KB 常驻）。core `gfx_bake_*` 补存/取 `hz`+`hz_dirty`（`gfx.c`）——因 `fig_image_draw_*` 收尾会 `gfx_hash_hold(false)` 清掉 bake 设的 `hz_hold`，会让烘焙中途污染真实帧哈希。**关键正确性**：bake 尝试用 `!gfx_probing()` 门控（probe pass 里 `gfx_bake_begin` 直接返回 false，若在其里置 `s_thumb_tried` 会令真 pass 永不烘焙 → 缩略图永久不生成）。driver 盘 `art_bg` 填白，圆形掩膜让其缩略图读作圆盘而非白方块。未编译未烧录，待 §5 类实机验收。

## 8. 讨论：picker 左右滑动切到新盘时掉帧（分析，未改）

**现象**：选择表盘界面左右滑动，滑到新移植的 mn 盘时易掉帧。

**每帧工作量**（`fig__face_draw` picker 段，face.c:1540-1566）：`gap = 466*k+22 ≈ 302`，`for` 里 `if (fabsf(o) >= 466) continue` → 同帧可见约 **3 个盘**，每个都 `draw_face(fi, &g, ...)` 用缩小变换 `g` **完整矢量重画**（外加一圈 `fig_gfx_arc` 边框）。picker 期 `z<0.999`、`s_mn_thumb=true`，矢量盘**不走** 烘焙底板/保留帧移动件（那些路径要求 `z>0.999` 的 live 态），所以是 3 张满矢量盘 × 60 fps。

**为何是矢量盘而非 art 盘**：art 盘（mn9/11/12/13）在 picker 里本就只画占位图（现改小图 blit，很便宜），**不是**掉帧来源。掉帧来自重矢量盘：`mn0` 经典（双环+刻度+指针）、`mn4/mn5` 怀表（60 分针刻度 + 罗马/阿拉伯数字 `fig_text` + 指针 + 子盘）、`mn7` 极简、`mn10` 机器人，叠加基础盘（modular 等的槽位/complication 文字）。其中最贵的是**逐字 `fig_text` 光栅化**（刻度数字、时分秒文本）与多条 `arc/line`——每帧 × 3 盘重复。

**与 §7 缩略图同源、可同法治**：把 art 盘的「一次性烘焙小图 + picker 内 blit」模式推广到这些重矢量盘——每盘烘一张 280² 小图缓存，picker 静止/滑动期直接 blit 小图替代整张矢量重画，把「~3 次满矢量渲染/帧」降为「~3 次小图 memcpy/帧」即可消掉滑动掉帧。`gfx_bake_*` 已具备隔离烘焙能力（含本轮 `hz`/`hz_dirty` 补全），mn0 已有 `s_base`、怀表/极简可复用同法。**取舍待定**：①烘焙时机（进 picker 批量烘 4~N 张会有一次性卡顿 vs 惰性逐盘烘把成本摊到各帧）；②内存（每 280² RGB888 ≈ 235 KB，多盘叠加需评估 PSRAM 余量与释放时机，离开 picker 释放）；③矢量盘指针是动态的，缩略图取某一静止时刻即可（与 art 盘同理，picker 已 `mn_thumb_snap` 冻结时刻）；④是否连基础盘（modular 等）一起烘。

**建议**：先按 §5 验本轮 art 缩略图无回归并复测滑动帧率（确认 art 段确实变轻），再决定是否对 mn0/mn4/mn5/mn7/mn10 铺同一套矢量盘 picker 缩略图烘焙。请用户实机回贴滑动帧率数据后定案。

## 9. 记录（追加）

- 2026-12-21：用户报「驾驶表盘画面完全不对」（贴实机图：刻度/数字/指针/`0 km/h` 均正常，唯中央 300×300 的 `E_DRIVER_FACES` 插画是一团横条噪声）。**与本轮缩略图改动无关**（我只动了 `fig__dial_art_draw` 非恒等分支与 `gfx_bake_*` 哈希存取，未碰 `driver_draw` 恒等 live 路径），是 driver 盘**既有资源 bug**，选它验证才暴露。排查：`driver_faces.bin` 头 `count=3,size=300` 与 `driver_draw` 硬编码 300 一致；`dial_bank.bin` 里 `DRIVER_FACES` entry 正确（type=5,size=810000,w=h=300,frames=3）；blit 数学无误。把资产按 `parse_driver` 逻辑还原成 PNG → **本身就是噪声** → 定位到生成端解码错误。根因：`tools/gen_dial_assets.py` 的 `parse_driver` RLE 解码里，白色跳过 run 的 `else` 分支只做了换行 `y+=1`，**漏了推进光标 `x += run`**（对照源固件正确解码器 `MotoNav-1.75C-IDF/tools/driver_pack.py` 的 `decode_face`：白 run `x += run`、且每个 run 后统一 `while x>=size: x-=size; y+=1`）。白 run 不推进 → 后续 run 全部错位 → 整图打散。已按 `decode_face` 重写 `parse_driver` 内层循环（colored 分支 `if x<size` 写像素后 `x+=1`；white 分支 `x+=run`；run 后统一换行）。用修正逻辑重解码 frame0 已还原成正常「平静驾驶员握方向盘」头像，确认修复。**待用户**：重跑 `python tools/gen_dial_assets.py` 重烘 `dial_bank.bin`（含三态插画），再重新编译烧录；live 与 picker 缩略图同时恢复正常。dog/halo/summer 用不同解码（palette+alpha 线性推进），不受影响。未编译未烧录。

- 2026-12-21：驾驶盘**文字尺寸对齐 MotoNav**。核对：MotoNav `DialDriver.h` 全用 `cn24`（HarmonyOS Sans SC 24px）× scale（刻度数字 ×0.85≈20、底部速度 ×1.0=24、km/h ×0.55≈13），且刻度/数字是每帧矢量现画（非烘焙）。HYC 原用 Wear 角色 `NUMERAL_SMALL`(60)/`NUMERAL_LARGE`(100)/`LABEL_SMALL`(26)，比原版大 3–4 倍，100px 底部数字还溢出 r43 子圆盘。figOS 无这么小的 numeral 角色（最小 `NUMERAL_EXTRA_SMALL`=48），故用 `fig_text_scaled` 缩：`lbl=NUMERAL_EXTRA_SMALL×20.4/48`、`num=×24/48`、`unit=LABEL_SMALL×13.2/26`（同 `face_classic.c:dc_text` 的缩放先例）。改 `fig_dial_art.c:driver_draw` 四处（刻度数字/底部数字/`--`/km/h）；位置坐标本就与 MotoNav 一致未动；picker 缩略图走同一 `driver_draw` 自动继承。未编译未烧录。

- 2026-12-21：**修复选择 art 盘瞬间卡顿**。四款 art 盘（dog 1.33MB/7条、halo 1.09MB/5条、summer 257KB/2条、driver 791KB/1条，RGBA8888/RGB888/RGB565/调色板各异）选中瞬间在帧任务里同步 `heap_caps_malloc + 从 flash memcpy ~1MB + 逐位 CRC32`（每字节 8 次循环，dog≈1060 万次迭代）→ 单帧远超 16.6ms → 掉帧。且 `set_face` 无条件 `fig__dial_art_release()`、`thumb_bake` 烘完也 release → 选中即整块重载。两处修：① `load_entry` 的 CRC 用 `#if defined(HOST)||defined(FIG_BOARD_CROWPANEL)` 只对分区读保留，内嵌路径（32MB 板，bank 在 app 镜像内、启动已校验）跳过；② 缓存复用——`thumb_bake` 去掉 release（烘完保留加载），`face.c` 加 `face_is_art(fi)`（MN9/11/12/13），`set_face` 与 `fig__face_leave` 改为**仅在切到非 art 盘时** release，选中 art 盘复用缩略图那次加载。安全：picker 居中盘 z→1 走 live 路径，`*_draw` 开头都先 `fig__dial_art_load`（不同盘会重载），`s_thumb` 独立于 `s_blob`，无 use-after-free。改 `fig_dial_art.c`(load_entry+thumb_bake)、`face.c`(helper+set_face+face_leave)。未编译未烧录；生效仍需 `idf.py fullclean` 重刷。

- 2026-12-22：**光环盘选中后无法显示 + 删 dog（接 PLAN-020 §10.6）**。烧录 boot 预热 fst + 删 dog 的新 build 后，用户报选中光环显示占位图。$MEM：`psram free=454,340 / largest=262,144 / minEver=187,068`。定性：**这是 PLAN-020 回退 2a（MultiNet 改回开机常驻 ~2.9MB）的连锁代价，不是删 dog 引入**。idle PSRAM 只剩 ~1.26MB，而光环 blob ~1.09MB（最大单条 `E_HALO_COLD` 651KB RGB888）、驾驶 ~0.87MB；叠加 picker 缩略图缓存（`THUMB_S=280`→每张 230KB，浏览 3 款 ~696KB，仅 `fig__face_leave` 才释放）+ 上一条记录「选中保留 blob」让浏览期一直占着一款 ~1MB + thumb_bake 里 651KB `big` → 碎片化到 `largest=256KB < 651KB` → `load_entry` 失败 → placeholder。夏天盘(0.25MB)不受影响、能显示，印证是体量阈值问题。**缓解（本次落地）**：`fig_dial_art.c:fig__dial_art_draw` 的 live(identity) 分支进入 `switch` 前加 `fig__dial_art_thumbs_release()`——settled 全屏盘面本就不用缩略图，先腾出 ~700KB 连续空间，光环/驾驶 blob 才装得下。**残留**：① picker 里 halo/driver 的**预览缩略图**仍可能是占位（thumb_bake 需 blob1.09+big0.65=1.74MB > idle1.26MB，烘不动），只有选中全屏后才显示；② 根子在总预算，**durable 修法需把 art 盘底图（或 gfx 帧缓冲）改 RGB565**——halo COLD 651→327KB、driver 791→400KB，可让预览与并存都宽松，但属 gfx core / 生成器改动，待用户拍板。未编译未烧录。

- 2026-12-22：**§10 缓解实机验收——光环可显示，但 PSRAM 贴地**。烧录 `thumbs_release` 缓解后，用户报选中光环**已能正常显示**（缓解达成）。但同态 $MEM 危险：`psram free=55,584 / largest=3,008 / minEver=55,584`（int8/intDMA minEver 仍 7,748/8，本次未动 boot create）。解读：光环 blob(~1.09MB) 在 MultiNet 常驻(~2.9MB) 之后**几乎吃光全部 PSRAM 余量**，只剩 54KB / 最大连续块 3KB —— 是「贴地显示」不是「健康显示」。此刻任何再分配都可能失败：语音开 app、切别的盘（`thumb_bake` 651KB `big`）、HTTPS/BLE 缓冲都塞不进；「唤醒下命令崩」的坑可能从 fst 那次**转移**到光环显示时开 app 那次。性能日志同时坐实独立卡顿问题：`19.7 frames drawn/s`，每帧 **217k px 全重绘 + 全重发**（`0 only a moving part`、`0 skipped`），`conv 15.9ms` 是发送大头 → **移动件路径没生效**。**纠正上一条 §10 的「565 顺带砍半发送带宽、治慢帧」说法**：`fig_image_draw_rgb888` 现是 888(blob)→888(fb) 近拷贝，改 565 会变成每帧全屏 217k px 逐像素 565→888 展开 → **省 PSRAM 但加每帧 CPU，与 19.7fps 打架**（`E_HALO_GUIDE` 的 2 字节是调色板索引，非 565 颜色）。**排期结论**：先修「每帧整屏重绘」的保留帧/移动件路径（治卡顿，且让 565 只在重合成时展开、近乎免费），再评估 565；且光环显示后仅剩 54KB，须优先扩余量（下一候选：把 MultiNet create 错开到 BLE/panel 之后抬 intDMA 谷底，或 565 缩 halo blob ~360KB）。
