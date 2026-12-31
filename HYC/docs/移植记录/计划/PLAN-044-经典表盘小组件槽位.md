# PLAN-044 经典表盘（mn0）接入小组件槽位

## 1. 目标与范围

用户从截图指出经典表盘 `mn0` 上的三处空白（左、右、下），要求增加三个可编辑小组件槽位，效果与前三款原生表盘一致。用户先确认「槽位进 moving pass」，真机前评估后改为主张**小组件位于表盘背景与指针之间的中间层**，故回退 moving pass 重画，保留槽位本身。

**范围**：只给 `mn0` 加 3 个圆槽。不改 `FACES[]` 其它表盘、不改槽位上限、不改 provider 注册表、不改 BLE 协议、不动 iOS、不动 moving part 机制。

## 2. 勘察结论

- 整条 complication 链路是数据驱动的：`fig__face_edge()` 对任何 `off[i] < NFACES` 都显示 Edit；`slot_at()`、`pl_enter()`、`resolve()`、`query()`、`fig__face_step()` 的 5 s / 分钟刷新、`slot_key` 的 `fc.<face>.<slot>` 持久化、`open_slot()` 全部按 `FACES[fi].n` 与 `s[]` 通用。mn 表盘此前只是 `n = 0`。
- 硬约束：`face_t.s[3]`、`SC[NFACES][3]`、`SC[fi*3+si]`，且 `slot_at()` 用返回值 3 表示 hero，槽索引只能是 0..2。本计划正好用满 3 个。
- `SH_INLINE` 只在 `fi == F_BOLD` 分支渲染内容（虚线框也是固定 `C-120`），故三个槽全部用 `SH_CIRCLE`。
- 截图 462×466，x 乘 1.0087 得面板参考系（466×466，C=233）。红框解析：左 (125,224)、右 (338,220)、下 (231,331)，距盘心 98~109。

### 与经典盘既有元素的位置核对（`face_classic.c`）

| 元素 | 位置 | 结论 |
|---|---|---|
| 数字 "9"/"3"/"6" | (75,233.5)/(391,233.5)/(233,379.5)，48 px | d=72 圆盘与字形留 1~4 px 间隙；下槽中心上移到 y=325 避开 "6" 上沿 |
| logo | (200,115)–(266,171) | 不冲突 |
| 装饰点（r=150，120/150/210/240°） | (363,308)/(308,363)/(158,363)/(103,308) | 不冲突或仅擦边 |
| 内环 r=176 / 外环 r=210 / 60 条刻度 | — | 圆盘最远点距盘心 ≤145 < 176，不压刻度环 |
| 指针（时针 98 / 分针 148 / 秒针 158） | 从盘心放射 | **三槽都在扫掠半径内**，见 §3 |
| `fig__classic_moving_box` | (65,65)–(402,402)，R=168 | 三槽都在框内 |

红框本身只有 50~60 px，直接当圆槽太小：`render_circle` 的 `inner = d - 30`，中文两字最小 20 px 字号需 ~40 px 宽，d=60 → inner=30 会被 ellipsize。取 **d=72**（inner=42）。**实测暴露的问题**：d=72 时农历月名仍被 ellipsize 成「…」——纯文字两行分支的主行原用 `SZ_SHORT_TITLED`（下限 24 px），CJK 全角两字约 49 px > 42；已改为主行 `SZ_TWO_LINE`（24→16 px）+ `max_w = inner + 10`，见 PLAN-043。

左右两槽 y 故意差 4 px（224 / 220），使 `slot_x()` 的同 y 对称重排不触发，只填一个槽时位置不会自动跑到中间。

## 3. 关键设计：分层顺序（背景 → 槽位 → 指针）

HYC 是 retained-frame 增量架构：`fig_screen_t` 的 `.draw` 画静止内容、`.draw_moving` 画每帧会动的部分、`.moving_box` 是那块矩形。每帧先用 `.draw` 做 probe 算 hash（此时 `fig__nav_still_only = true`，跳过 `.draw_moving`）；静止帧没变就只在各 region clip 下重跑一次完整 `draw_all()` 并只发这些矩形。`nav.c:814` 的顺序是 `s->draw()` 之后才 `if (s->draw_moving && !fig__nav_still_only) s->draw_moving(&g, a)`，注释即 "over the rest"。`docs/components.md:1019` 要求每帧变化的内容不能写进 `.draw`，否则退化成全帧重发。

经典盘对应（PLAN-021）：`.draw` → `fig__face_draw → draw_face()`；`.draw_moving` → `fig__face_draw_moving → fig__classic_draw_moving()`（三针 + 中枢）；`.moving_box` → `fig__classic_moving_box()`；门控 `classic_mv_now()` 只在 settled 主页、原生缩放、非缩略图、盘为 mn0/mn14 时启用。PLAN-021 之前是每帧 217k px 全重发、19.7 fps，故**不可**为了省事关掉 moving part 退回全帧。

`draw_face()` 内的顺序本来就是：`draw_mn_dial()` 画底图（数字/logo/刻度环）→ 天气 rim 特效 → `draw_slots()` → hero / OS 层 → 编辑器虚线框。指针由 `.draw_moving` 在 `.draw` **之后**画。因此只要把槽位留在静止层，自然得到用户要的中间层：

| 层 | 内容 | 由谁画 |
|---|---|---|
| 1 背景 | 经典盘底图（数字 9/3/6、logo、刻度环、装饰点） | `draw_mn_dial()` in `.draw` |
| 2 小组件 | 三个 `FC_DISK` 实心圆盘 + 文字/图标 | `draw_slots()` in `.draw` |
| 3 指针 | 时针 / 分针 / 红秒针 / 中枢 | `fig__classic_draw_moving()` in `.draw_moving` |

**结论：无需改 moving part 机制，也无需改 boxes。** 槽位在 `fig__classic_moving_box` (65,65)–(402,402) 内，retained 帧每个 region 都会完整重跑 `.draw`（含槽位）再跑 `.draw_moving`，顺序天然正确；`fig__face_moving_boxes` 不必动。槽位是静止内容（provider 数据 5 s / 分钟刷新、push 触发 `fig_comp_changed`），写进 `.draw` 完全符合契约：数据变 → hash 变 → 正常全帧刷新，否则保持 only-moving-part 帧。

**已回退的尝试**：曾把 `draw_face()` 槽位循环抽成 `draw_slots()` 后在 `fig__face_draw_moving()` 末尾追加 `draw_slots(curFace, f, a, true)`，让圆盘压在指针上。用户评估后认为"悬浮/遮挡"效果不好，期望组件处于背景与指针之间，故删除该调用；`draw_slots()` 抽函数保留（纯搬移、零行为变化，使 `draw_face()` 结构更清晰）。

其它场景：
- 编辑器（`M.mode==2`）不满足 `classic_mv_now()`，不走 moving pass，指针在 base 的 `mn_classic` 内先画、槽位随后画，此时槽位**仍在指针之上**（编辑器里没有指针运动，不影响选槽位）；
- picker 缩略图：`fi >= F_MN0` 走 `fig__dial_art_thumb_for` 烘焙 RGB565 并 `continue`，不调用 `draw_face`，故缩略图不显示槽位；
- `mn14` 共用 `fig__classic_set_variant(1)` 且 `classic_mv_now()` 也对其启用，但它 `n=0`，`draw_slots` 内循环 0 次，无开销。其 `draw_info_simple3d` 在 (122,200)/(122,238)/(358,200)/(345,240) 的信息板与本计划的左右槽位置重合，故本轮**不给 mn14 加槽**，以后需要另选位置。

`draw_slots` 放在 `draw_face` 之前定义（face.c:1349），所依赖的 `colours/effective/slot_x/digit_box/render_circle/render_inline/render_chip/wake_k/wake_a/about` 均在其之前定义。

## 4. 改动文件

| 文件 | 改动 |
|---|---|
| `components/figos/sys/face.c` | `FACES[F_MN0]` 由 `n=0` 改为 3 个 `SH_CIRCLE` 槽；抽 `draw_slots()`（约 51 行，纯搬移）；`draw_face()` 槽位段替换为 `draw_slots(fi,f,a,live)`；`fig__face_draw_moving()` 保持原样（曾追加的 `draw_slots(curFace,f,a,true)` 已按用户意见回退） |
| `design/os/face-model.md` | §2 表格加 Classic 行、补分层顺序与缩略图说明 |
| `docs/移植记录/计划/PLAN-044…`、`计划总表.md`、`TASKS.md` | 计划、总表第 50 条、T-175 |

默认 provider 按用户要求取现成的：`sys.battery`（左）、`timer.left`→`stopwatch.time`（右）、`sys.lunar`（下，PLAN-043 新增、无图标纯文字）。`def[]` 只在 NVS 未设 `fc.mn0.<slot>` 时生效，用户可在编辑器里随时换成 15 个 provider 中的任意一个或「无」。

## 5. 静态核验

- 全量 `bin/figos lint` 仍为 **3 errors / 28 warnings**（既有 baseline），无新增项。
- `git diff --check` 干净；`face.c` 保持 LF；括号配平增量左右一致。
- 定义顺序、`SC[fi*3+si]` 索引、`slot_key` 键长（`fc.mn0.b` 等远小于 `char k[16]`）、`order/def[3]` 数组长度、`moving_box` 覆盖范围逐项核对。
- 按铁律**未编译 / 未烧录 / 未提交**，未跑含 host 编译的 `figos check` / `sim`。

## 6. 验收（用户本地）

1. 长按表盘 → 选「经典」→ Edit：应出现 3 个虚线圆框（左 / 右 / 下），点任一个进入 provider 列表（15 项 + 「无」）。
2. 默认应显示电量 / 计时器 / 农历；切换 provider 后写 `fc.mn0.<slot>`，重连与重启后保持。
3. **重点看分层**：秒针扫过三个圆盘时应**盖在圆盘之上**（指针连续、圆盘文字短暂被针划过），符合"背景 → 小组件 → 指针"的中间层期望；性能日志应仍是 `only a moving part` 帧而非每帧全帧重发，无残影/闪烁。
4. 数字 "9"/"3"/"6"、logo、刻度环不被遮挡；实心圆盘是否压住经典盘图案由真机观感定夺，必要时微调 x/y/d。
5. picker 里经典盘缩略图仍显示烘焙图（无槽位），编辑器与主页显示槽位。
6. 含表盘的 `p2-face` / `p3-faces` / `p3-face-edit` 等 golden 截图需复核（多表的 provider 列表不变，但 mn0 主页截图多了三个圆盘）。

## 7. 已知风险

- 槽位首次把静止内容放进 `fig__classic_moving_box` 覆盖区；retained 帧的 region 绘制会完整重跑 `.draw`（含 `draw_slots`）再跑 `.draw_moving`，静态分析顺序正确，但真机 / `figos sim` 仍需按 §6 第 3 项确认无残影/闪烁、性能日志仍为 only-moving-part 帧。
- 每帧在 moving 通道多画 3 个圆盘（约 12k px 覆盖），开销落在已有的 337×337 发送框内，预期可接受，需看性能日志确认。
- 指针划过圆盘时文字会被短暂遮挡（用户已明确接受该分层取舍）；若希望文字始终清晰，可把槽位移到 R>168 的框外，或给圆盘加半透明，但后者损失对比度。
- d=72 是"不压数字"与"中文两行放得下"的折中；若实际观感偏小或偏大，可在 68~80 间微调，超过 80 会开始压到 "9"/"3"/"6" 字形。
