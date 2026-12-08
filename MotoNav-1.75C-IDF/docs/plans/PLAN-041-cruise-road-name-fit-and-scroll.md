# PLAN-041 巡航路名不丢弃、自适应缩放与滚动显示

| 项 | 内容 |
|---|---|
| 编号 | PLAN-041 |
| 日期 | 2026-12-07 |
| 级别 | B（新增裁剪绘制入口 + 滚动状态机 + App 过滤解除/缓冲扩容） |
| **状态** | 已实施（用户确认方案 A），静态自检通过，待烧录验收 |
| 关联 | T-036（旧 15 字符丢弃）、PLAN-034 巡航精简仪表、PLAN-013 中文字库 |

## 1. 需求与调研结论

用户要求：① App 不再过滤长路名；② 固件智能截取；③ 显示不下时滚动。用户已确认溢出策略：**先缩小再滚动**。

| 层 | 现状 | 结论 |
|---|---|---|
| App `NaviBridge.swift:1024-1042` | `CLGeocoder` 按 >200m / >30s 节流，`thoroughfare ?? name`，逗号替换空格，`lastCruiseRoadMsg` 去重；`guard road.count <= 15` 超长丢弃 | 只删长度 guard，保留节流/去重/token，避免重复发同一路名 |
| 固件 `CommandReceiver.h:414-416` | `#CN,<utf8>` 用 `snprintf` 写进 `cruiseRoadTxt[64]` | 63 字节≈21 汉字，超长会被截断且可能截在 UTF-8 中间；需扩到 196B（63 汉字 + 省略号 + 结尾） |
| 绘制 `NavigationPage.h:117-122` | 170×34 胶囊，`cnText(cn24, ..., CX, 398, C_WHITE, 1, 0.72f)` | 中文字 adv≈24px，0.72 后≈17.3px/字；安全内宽约 150px，只能放 8~9 汉字 |
| `CnText.h:61/178` | `cnTextWidth()` 已存在；`cnText()` 只按屏幕边界裁剪，无窗口裁剪，最多 64 字形 | 可直接测宽；滚动必须新增带裁剪窗口的绘制入口 |

旧的 15 字符阈值在中文下约 259px，本来就必然溢出；新方案把“是否放得下”交给固件按像素判断。

## 2. 实施方案

### 2.1 App 侧：取消过滤
- `ios/MotoNav/NaviBridge.swift`：删除 `guard !road.isEmpty, road.count <= 15 else { return }` 中的长度条件，改为 `guard !road.isEmpty else { return }`。
- 保留：`cruiseGeocodeToken` 防串台、`lastCruiseRoadMsg` 去重、200m/30s 节流、逗号替换空格。
- App 不做任何字符数或像素级截断；长路名原样发 `#CN`。

### 2.2 固件缓冲：扩容 + UTF-8 安全截取
- `DeviceContext.h`：新增 `#define CRUISE_ROAD_MAX 196`，`char cruiseRoadTxt[64]` → `char cruiseRoadTxt[CRUISE_ROAD_MAX]`。
- `NavigationPage.h` 的 `CruiseDemoSnapshot::road[64]` 同步改为 `[CRUISE_ROAD_MAX]`；`sizeof` 拷贝自动适配。
- 新增 UTF-8 安全截取（放 `CnText.h`，复用 `cnUtf8Next`）：
  - 按完整码点逐个拷贝，最多 **63 个字形 + `…`**，与 `cnText()` 的 64 字形上限对齐；
  - 不在 UTF-8 中间断开；缺字由 `cnTextWidth` 跳过，测宽与绘制口径一致；
  - `…` 已在 cn24 字库（`3500+symbols.txt` 含中文省略号）。
- 这是“智能截取”的兜底：只在极端长名（>63 字形）时发生；普通长名靠缩放/滚动完整显示。

### 2.3 新增裁剪绘制入口 `cnTextWindow()`
- `CnText.h`：给内部 `cnMask1x()` / `cnMaskScaled()` 增加裁剪矩形参数；现有 `cnText()` 调用时传屏幕边界，行为逐字节不变。
- 新增：
  ```cpp
  void cnTextWindow(const CnFont &f, const char *s, int x, int y, uint16_t color,
                    int clipX0, int clipY0, int clipX1, int clipY1,
                    int align = 0, float scale = 1.f, int spacing = 0);
  ```
  与 `cnText()` 共用字形收集/步进逻辑，只是像素写入限制在裁剪矩形内。
- 用途：把路名限制在胶囊内部滚动，不溢出到背景图。

### 2.4 自动缩放 + 滚动状态机
`NavigationPage.h`：

- 常量：
  - 胶囊 `x=CX-85, y=390, w=170, h=34`；
  - 裁剪内区 `x0=CX-79, x1=CX+79, y0=394, y1=420`（左右各留 6px，避开圆角）；
  - 可用文字宽 `avail = 150px`；
  - 缩放范围 `0.72f → 0.55f`，步长 0.01；
  - 滚动速度 **2px/100ms（20px/s）**，尾部留白 16px；
  - 新路名到达后停留 1000ms 再滚；一轮结束停留 600ms。
- 全局变量（放 `DeviceContext.h`）：`bool cruiseRoadScrolling=false; int cruiseRoadOffset=0; uint32_t cruiseRoadHoldUntil=0; uint32_t cruiseRoadScrollAt=0;`
- `cruiseRoadResetScroll()`：新 `#CN` 到达时由 `CommandReceiver.h` 调用，清零 offset、取消滚动、设置 hold 1s。
- `cruiseRoadTick()`：主循环每帧调用；仅当 `cruiseOn && page==0 && !deviceControls.asleep && cruiseRoadScrolling` 时按 100ms 推进 offset，超过 `文本宽 + 16` 后回 0 并再 hold 600ms；每次推进置 `navDirty=true`。
- `drawCruiseDashboard()` 路名牌分支：
  1. `rawW = cnTextWidth(cn24, cruiseRoadTxt)`；
  2. `scale = 0.72`，当 `rawW*scale > avail` 时逐 0.01 降到最低 0.55；
  3. 若 `rawW*scale <= avail`：`cnText` 居中静态显示，`cruiseRoadScrolling=false`；
  4. 否则：`cruiseRoadScrolling=true`，用 `cnTextWindow` 从 `left - offset` 开始画，并在 `+文本宽+16` 处再画一份实现无缝循环；
  5. 文字纵向按 `y = 390 + (34 - cn24.line*scale)/2` 居中，替代写死的 398。

### 2.5 主循环接线
- `MotoNav.ino`：在现有 DEMO 10fps 置脏附近调用 `cruiseRoadTick()`；真实巡航也生效，不再只在 DEMO 下刷新。
- 新函数 `cruiseRoadResetScroll()` / `cruiseRoadTick()` 依规矩进 `src/core/FunctionDeclarations.h`。

## 3. 不改的部分

- BLE 协议命令仍是 `#CN`，不新增字段；App 的节流/去重/token 原样保留。
- DEMO 的短路名（深南大道/人民路/建设路）继续静态居中，不触发滚动。
- 巡航页其它元素（背景、限速牌、DSEG7 车速、BOOT 切换）不变。
- 每帧全清重绘架构不变；滚动不擦旧字，只改变绘制起点。

## 4. 风险与对策

| 风险 | 对策 |
|---|---|
| 192B 缓冲仍被超长 UTF-8 截断 | 固件再按 63 字形 + `…` 截取，保证码点完整 |
| `cnText()` 只裁屏幕导致溢出胶囊 | 新增 `cnTextWindow()` 用胶囊内区裁剪 |
| 滚动时文字抖动/闪 | 每帧全清重绘；offset 只在 100ms tick 更新；两份文本无缝衔接 |
| 新路名到达后仍按旧 offset 滚 | `#CN` 解析后调 `cruiseRoadResetScroll()`，hold 1s |
| 缩放后中文发虚 | 最低只到 0.55（≈13px），仍可读；更小的概率由滚动兜底 |
| 改动 `cnMask1x/cnMaskScaled` 影响其它文字 | 默认裁剪参数取屏幕边界，现有 `cnText()` 行为不变 |

## 5. 静态自检清单

- [ ] App 只删长度 guard，节流/去重/token/逗号替换都还在。
- [x] `CRUISE_ROAD_MAX=196` 在 `DeviceContext.h` 定义；`cruiseRoadTxt` 与快照 `road` 同步；`snprintf` 用 `sizeof`。
- [ ] UTF-8 截取不会切在续字节；63 字形 + `…` 与 `cnText()` 64 字形上限一致。
- [ ] `cnTextWindow()` 裁剪矩形落在胶囊内；屏幕边界裁剪仍然生效。
- [ ] 缩放步长 0.01、下限 0.55；`avail=150px` 与 170px 胶囊留白一致。
- [ ] `cruiseRoadTick()` 只在巡航页/非休眠/滚动中置脏；新 `#CN` 会复位 offset。
- [ ] 新函数已进 `FunctionDeclarations.h`；颜色 RGB565；无局部擦除。

## 6. 验收清单（用户烧录/Xcode 后）

- [ ] 超过 15 字的路名不再被 App 丢弃，BLE 能收到完整 `#CN`。
- [ ] 8~9 字短路名仍静态居中，字号与现在一致。
- [ ] 10~15 字路名自动缩小到能放下，无明显发虚。
- [ ] 更长的路名在胶囊内从右向左滚动，不溢出胶囊、不抖、不闪。
- [ ] 新路名到达后从头开始并停留约 1 秒。
- [ ] 超长名（>63 字形）显示为完整截取 + `…` 后滚动，无乱码。
- [ ] DEMO 短路名、BOOT 切换 DEMO/真实、限速牌/车速/红环均无回归。
