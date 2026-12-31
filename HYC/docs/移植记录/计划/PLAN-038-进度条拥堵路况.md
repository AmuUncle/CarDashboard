# PLAN-038 导航进度条显示拥堵路况（#U 路况桶）

## 1. 背景与请求

用户问：iOS 高德 App 的全程进度条能显示拥堵情况，HYC 固件能否也做。核实后确认能实现：

- iOS `NaviBridge.pushTraffic()` 已按高德 `getTrafficStatuses()` 发 `#u,起点米,终点米,状态,...`（米 = 离路线起点；
  2 缓行 / 3 拥堵 / 4 严重拥堵；每 60 s 与 `updateTrafficStatus` 回调刷新，重算时清空），但该帧是给 MotoNav 小地图用的，
  HYC `fig_bt_gatt.c` 未解析（直接丢弃）。
- HYC `#NA` 已有全程总里程 `total_m`（高德 `routeLength`），与 `#u` 同一坐标基准，进度条比例 `frac=(total-remain)/total`
  可直接把路况段换算到条上。
- 样式 1/2 的底部进度条（`nm_progress` / `nl_progress`，160×6 px）画在动态层，每帧重绘；样式 0 的外圈全程环
  （`draw_trip_ring`，4 px）在静止层，随 `fig_guidance_version()` 重绘。

用户选定 **方案 B**：iOS 新增定长桶帧 `#U`（整条路线按里程等分 96 桶，每桶一个 `'0'..'3'` 字符），固件按像素/角度取桶着色；
**样式 0 一起做**。方案 A（固件直接解析 `#u`）不采用：`#u` 有 480 字符截断（约 34 段）且段长不均，拥堵多时会丢尾部。

## 2. 协议与数据

- 帧：`#U,<hex>`，`<hex>` 恰好 `FIG_GUIDANCE_JAM_N = 96` 个字符，每个字符一桶，按里程顺序：
  `'0'` 畅通 / `'1'` 缓行 / `'2'` 拥堵 / `'3'` 严重拥堵（与高德 `AMapNaviTrafficStatus` 2/3/4 对应 1/2/3）。
- 清空：裸 `#U`（同 `"#j"`、`"#h"` 约定）。长度不符或出现非 `'0'..'3'` 字符的帧整帧丢弃（保留旧桶）。
- 分派：`#U` 大小写敏感，精确匹配 `text[2] == '\0' || text[2] == ','`，避免误吞 `#UNPAIR` 等以 `#U` 开头的命令
  （同 `#G` 与 `#GPS` 的教训，PLAN-031/T-140）。
- 有效期：`fig__guidance_reset()`（断连 / UNPAIR / 手机 `C` / 离栈收尾）清空；`set_trip` 发现 `total_m` 变化（新路线）
  清空旧桶，等手机重发；到达 "A" 后不再重绘进度条，桶随 reset 清理。
- 手机侧时机：`pushTraffic` 内同步计算并发 `#U`（同内容去重 `lastJamMsg`）；拿不到路况列表时发裸 `#U` 清空；
  新路线（`mnNaviInfo` 中 `MapFeeder.onRoute` 成功）在 `updateTexts()` 的 `#NA` 发出**之后**重发 `pushTraffic(nil)`
  并清 `lastJamMsg`，避免固件先收 `#U`、后收新总长 `#NA` 把刚到的桶清掉。

## 3. 改动清单

### 固件（HYC）

| 文件 | 改动 |
|---|---|
| `components/figos/include/fig_guidance.h` | `FIG_GUIDANCE_JAM_N 96`；`fig_guidance_t` 增 `jam_n`、`jam[FIG_GUIDANCE_JAM_N]`；声明 `fig_guidance_jam_at(float)`、`fig__guidance_set_jam(const char *)` |
| `components/figos/sys/fig_guidance.c` | `fig__guidance_set_jam()` 十六进制桶解析（96 字符校验，空串清桶，`touch()` 递增 version 触发静止层重绘）；`fig_guidance_jam_at()`；`set_trip` 中 `total_m` 变化清桶；控制台 `guidance jam [hex]`；`DEMO_JAM` 96 桶示例（每圈 step 0 首帧设置，依次出现缓行/拥堵/严重）；快照打印 `jam=%d` |
| `components/figos/bt/fig_bt_gatt.c` | `parse_guidance_U()` + 精确分派（`#U` / `#U,`） |
| `apps/navigate/navigate_minimal.c` | 色板新增 `NM_JAM_HARD`（0x941e1c 深红，RGB565 电平合规）；`nm_jam_segs()`：合并相邻同状态桶，按 `x0 + i/n·W` 映射，缓行 `NM_AMBER` / 拥堵 `NM_RED` / 严重 `NM_JAM_HARD`，只画游标 `px` 右侧并让出两端圆角 `NM_PROG_R`；底轨与已走段绘制顺序不变 |
| `apps/navigate/navigate_lane3.c` | 同上：`NL_JAM_HARD`、`nl_jam_segs()`、`NL_PROG_R` |
| `apps/navigate/navigate.c` | 样式 0：`ring_arc_seg()` 任意起止弧；`draw_trip_ring()` 底环上按桶叠画前方路况弧（缓行 `th->warning` / 拥堵 `th->error` / 严重 `fig_color_dim(th->error, 0.62f)`），已行驶部分不画、随后由灰弧覆盖；`#U` 的 `touch()` 使 `s_anim_ver` 变化，静止层刷新 |

### iOS（MotoNav）

| 文件 | 改动 |
|---|---|
| `NaviBridge.swift` | `static let jamBuckets = 96`；`lastJamMsg`（`resetState` 清空）；`pushTraffic` 末尾 `pushJam(list)`、取不到列表发 `#U` 清空；`pushJam()` 按桶中心里程查 `AMapNaviTrafficStatus` 段生成 `#U,<hex>`；`sendJam()` 去重；`mnNaviInfo` 引入 `newRoute`，把 `pushTraffic(nil)` 移到 `updateTexts()` 之后并清 `lastJamMsg` 强制重发 |
| `BleLink.swift` | `"C"` 清屏清理的 navigation 集合补 `"#U"`（队列残留清掉；`lastState` 自动保留最新 `#U` 重连补发） |

## 4. 设计取舍

- **桶数 96**：160 px 条宽每桶约 1.67 px，足以表达拥堵分段；帧长 3 + 96 = 99 字节，远低于 BLE RX 上限 512 与 `#u` 的 480 截断线。
- **固件只存表**：不做任何路况聚合/计算，映射与状态全部在手机端（与 `#NA` 进度同一原则）。
- **颜色**：样式 1/2 独立色板，缓行/拥堵复用既有 `NM_AMBER`(0xfcba3c)/`NM_RED`(0xf4222c)（NL 同），严重拥堵新增深红 0x941e1c
  （R=0x94=8·18+4、G=0x1e=4·7+2、B=0x1c=8·3+4，符合文件内 RGB565 平涂电平约定）；样式 0 走主题色（`warning`/`error`/
  `error×0.62`），不引入固定色。
- **已行驶段**保持现有灰蓝；路况只标注前方（游标右侧），避免已走颜色与历史桶不一致产生误导。
- **圆角保护**：样式 1/2 的色段限制在 `[x0+4, x0+W-4]` 直段内，不破坏底轨 r=4 的圆角轮廓；色段本身 r=1 微圆角。
- 性能：96 桶合并同状态后通常 ≤ 10 段，每帧绘制开销可忽略；样式 0 只在 `#U` 更新的 `version` 变化时重绘静止层。

## 5. 验收

模拟器（无需真机）：
1. `bin\figos sim navigate` → 控制台 `guidance demo on 1`（样式 1）看底部进度条前方出现黄/红/深红分段；`guidance demo on 2`、`guidance demo on 0` 同理（样式 0 看外圈环弧段着色）。
2. `guidance jam <96 个 0..3 字符>` 自定义分段；`guidance jam` 清空恢复纯绿；`guidance` 快照看 `jam=96` / `jam=0`。
3. 无效帧（长度≠96 / 含 '4' 等）应保持旧桶不变（`jam` 不变）。

真机：
1. 导航中进度条前方出现与高德 App 一致的缓行/拥堵/严重拥堵色段（60 s 刷新，路况变化时 `updateTrafficStatus` 即时刷新）。
2. 重新规划后旧桶清除并换成新路线路况；结束导航/断连后回到纯绿底。
3. 三套样式（点按切换 0/1/2）均正常；样式 0 的环上色段与已走灰弧不重叠。

## 6. 状态

代码与文档完成，静态校验通过（`bin/figos lint navigate` 0/0、全量 lint 维持 3E/28W baseline；`git diff --check` 干净）。
按铁律助手未编译、未烧录、未提交，待用户本地编译固件 + Xcode 编译 iOS 后按 §5 验收。

## 7. 2026-12-30 真机全绿修复：改查全线路况（T-164）

用户真机验收（最新 iOS + 固件）反馈全程进度条始终纯绿。定位根因在 iOS 数据源：`manager.getTrafficStatuses()` 按高德官方定义只返回「**当前道路**的路况光柱信息」，既不是整条路线、也不是从路线 0 米起算；而 `pushJam()` 按 `[0, routeLength)` 的桶中心里程去匹配这段局部列表，绝大多数桶落在列表末尾之外，导致 96 桶几乎全为 `'0'`（畅通），固件绘制全绿。同理旧的 `#u` 路段起点也错位。

- **修复**：`NaviBridge.pushTraffic()` 不再使用回调参数 / `getTrafficStatuses()`，改为统一调用 `manager.getTrafficStatuses(withStartPosition: 0, distance: Int32(total))` 查询整条路线 `[0, routeLength)` 的光柱列表；`total = manager.naviRoute?.routeLength ?? cachedRouteLength`，`total <= 0` 或取不到列表时发裸 `#U` 清空。回调 `updateTrafficStatus` 与 `onTick()` 的 60 s 定时刷新仅作为刷新触发时机。
- **联动**：同列表继续供 `#u` 与 `pushJam(list, total:)` 使用，二者与 `#NA` 的 `total_m` 保持同一里程基准；固件侧无需改动。
- **测试桩**：`ios/tests/ride-ble-parity/check.py` 的 `AMapNaviDriveManager` 补 `getTrafficStatuses(withStartPosition:distance:)`。
- **静态**：测试桩 `py_compile` OK、`git diff --check` 干净；未编译、未烧录、未提交，待用户重装 iOS App 真机验收。

## 8. 2026-12-31 真机 jam=0 定位与三级数据源兜底（T-168）

用户真机串口 `guidance` 快照：`jam=0`（未收到任何合法 96 桶 `#U`），说明 iOS 侧压根没发出 `#U,<96字符>`。
定位：T-164 改为 `getTrafficStatuses(withStartPosition: 0, distance: Int32(total))`，恰好落在高德官方约束
`startPosition + distance ∈ (0, routeLength]` 的边界；SDK 在该边界可能返回 nil/空，`pushTraffic` 随即发裸 `#U` 清空，
于是固件始终 `jam=0`。另外高德 `AMapNaviTrafficBarView.updateTrafficBarWithTrafficStatuses:` 文档明确其光柱数组
可来自 `getTrafficStatuses()` / `updateTrafficStatus` 回调，并非「仅当前道路」。

修复（仅 iOS，固件协议与绘制不变）：
- `pushTraffic` 三级兜底：① `getTrafficStatuses(withStartPosition: 0, distance: Int32(total - 1))` 避开边界；
  ② `updateTrafficStatus` 回调数组；③ `getTrafficStatuses()`。任一非空即下发 `#u`/`#U`，全空才发裸 `#U`。
- `pushJam` 以列表累计长度 `covered` 作为桶中心基准：当 `covered` 与 `total` 接近时等价于原绝对里程定位；
  当列表只覆盖局部时按自身长度归一化，避免桶中心全部越界成全 0。
- 诊断日志（Xcode 控制台）：`[traffic] cb n=... navigating=...`、`[traffic] src=... total=... n=... sum=... states=...`、
  `[traffic] #U nb=96 non0=... head=...`、`[traffic] send #U 99 bytes` / `no list ... -> #U clear`。

验收：重编 iOS 后开导航，看 Xcode `[traffic]` 日志确认 `src`、状态分布与 `non0`，再看表上 `guidance` 快照
`jam=96` 且进度条前方出现黄/红/深红。若 `non0=0`（全程真畅通）属正常；若 `src=none` 再按日志进一步定位。
