# PLAN-040 导航路口放大图（仅 style 2 透视车道页）

- 状态：待验收
- 验收：待验收
- 负责人：助手实施 / 用户真机验收
- 关联：PLAN-034（style 2 透视车道页）、PLAN-025（导航 HUD）
- 效果图：`HYC/docs/mockups/nav_cross_image_ui.html`（+ `.png`，方案 A）

## 1. 目标与范围

把 iOS 高德导航回调 `showCrossImage:` 给到的「路口放大图」送到表上显示。用户定稿：

- **只改 style 2**（`apps/navigate/navigate_lane3.c`）；style 0（MotoNav 大箭头页）、style 1（极简版）保持原样不动。
- 视觉选 **方案 A「主行替换」**：放大图 300×192 卡片（x=83, y=158，圆角 26 px）顶替「大箭头 + 透视车道带」；
  顶部距离（y=68）、左上灯数胶囊、右上限速、路名行（y=368）、底部进度（y=400）、外圈琥珀倒计时环（r=222）全部原位保留。
- 图只存 **PSRAM**（RGB565 115200 B），不写 flash；无图 / `#XH` / 到达 / 复位（断连、UNPAIR、`C`、退出收尾）即回落到原版式。

## 2. 协议

### 2.1 BLE bulk（`M` 帧，type=8）

沿用 `BleLink.sendBulk` 的分片格式（`M type id parts seq total off payload`，15 字节头），type=8 由 HYC 新增的
`fig_cross.c` 接收（其余 type 仍走 `fig_userbg.c`）。载荷布局（小端）：

| 偏移 | 内容 |
|---|---|
| 0..1 | 宽 = 300 |
| 2..3 | 高 = 192 |
| 4 | 位深 = 4（16 色） |
| 5 | 格式版本 = 1 |
| 6..7 | 保留 0 |
| 8..39 | 16 个 RGB565 调色板项（不足补 0） |
| 40.. | PackBits 压缩的 4bpp 打包字节流（高半字节在前，展开 28800 字节） |

PackBits 控制字节 `c`：`0x00..0x7F` → 后跟 `c+1` 个字面字节；`0x80..0xFF` → 后跟 1 字节，重复 `(c-0x80+2)` 次。
最坏（不可压）约 29.1 KB（上限 `FIG_CROSS_MAX_WIRE = 32768`，iOS `maxPayload = 32000`）；示意图约 4~10 KB。
固件整包收齐后一次性解码（约 1~3 ms），成功回 `K,8,<id>`，失败回 `XERR,<原因>` + `K,8,<id>`。

### 2.2 文本帧

- `#XH`（3 字节）：手机收起放大图（`mnCrossHide` / 会话复位）→ 固件 `fig__cross_clear()`。
- 复位：`fig__guidance_reset()` 内调用 `fig__cross_clear()`，覆盖断连 / UNPAIR / 手机 `C` / 到达收尾 / 离开导航页。

## 3. 改动清单

### 固件（HYC）

| 文件 | 改动 |
|---|---|
| `components/figos/include/fig_cross.h`（新） | 常量 `FIG_CROSS_BULK_TYPE=8`、`FIG_CROSS_W/H=300×192`、`FIG_CROSS_MAX_WIRE=32768`；API `fig__cross_feed()` / `fig_cross_pixels()` / `fig_cross_version()` / `fig__cross_clear()` |
| `components/figos/sys/fig_cross.c`（新） | 分片重组（PGM 位图 512 B，`parts ≤ 4096`）、流式 PackBits 解码到 PSRAM RGB565、四角按 r=26 刷黑（页面黑底等价圆角）、新图解码成功才替换旧图并 `s_version++`；`#XH`/复位释放位图 |
| `components/figos/bt/fig_bt_gatt.c` | `'M'` 路由：`data[1]==8` → `fig__cross_feed`，其余 → `fig__userbg_feed`；新增 `#XH` 文本分支 |
| `components/figos/sys/fig_guidance.c` | `fig__guidance_reset()` 末尾调 `fig__cross_clear()` |
| `apps/navigate/navigate_lane3.c` | 新增 `nl_cross_visible()`（有图 + `fig_guidance_active()` + 未到达）、`nl_cross_card()`（`fig_image_draw_rgb565` token=图版本号）；`nav_lane3_draw()` 有图时只画卡片，否则画原大箭头 + 车道带；其余绘制（环、距离、角标、路名、进度）不变 |
| `components/figos/CMakeLists.txt`、`tools/host/Makefile` | 源列表加入 `sys/fig_cross.c` |

### iOS（MotoNav）

| 文件 | 改动 |
|---|---|
| `MotoNav/CrossImageEncoder.swift`（新） | `CrossImageEncoder.encode(UIImage) -> Data?`：等比适配 300×192（底色 `#0d1522`）→ 中位切分 16 色（RGB565）→ 最近邻映射 → 4bpp 打包 → PackBits → 载荷；`bulkType=8`、`maxPayload=32000` |
| `MotoNav/NaviBridge.swift` | `mnCrossShow`：`uiCrossImage = image` 后 `sendCrossToWatch(image)`（后台线程编码，`crossEncodeGen` 代次防旧图覆盖，回主线程 `sendBulk(type: 8, id: 递增, data:)`）；`mnCrossHide` 与 `resetState()` 调 `dropCrossOnWatch()`（代次 +1，曾下发过则 `send("#XH")`） |
| `MotoNav.xcodeproj/project.pbxproj` | 四处注册 `CrossImageEncoder.swift` |

## 4. 验收标准

1. 固件串口看到 `I (...) cross: rx id=<n> <bytes> bytes -> v<k>`，随后 iOS 侧 bulk 队列完成（无 `XERR`）。
2. style 2 导航页：收到图后放大图 300×192 圆角卡片出现在 (83,158)–(383,350)，大箭头与透视车道带消失；
   顶部距离、左灯数胶囊、右限速、底部路名、进度条、外圈倒计时环仍正常。
3. 收起（高德 `hideCrossImage`、导航结束、断连）后立即回到原 style 2 版式（大箭头 + 车道带），底面无残留。
4. style 0 / style 1 页面完全不受影响（收到 type=8 帧也不显示）。
5. 换图（同一路口不同帧 / 下一路口）：卡片更新为新图，无闪烁残影。

## 5. 真机验证步骤

1. **固件**：`HYC` 下正常 `idf.py -p COMx build flash monitor`（新增了源文件，重新 build 即可；分区表未变，无需 fullclean）。
2. **iOS**：Xcode 重新编译安装（新文件已进工程），连表配对、开高德导航。
3. HYC 导航页点按切到 **style 2**（布局循环 0→1→2，或 `guidance style 2`）。
4. 选一个会出路口放大图的路口（多岔 / 立交 / 复杂左转），临近路口时高德触发 `showCrossImage:`；
   看表上是否出图、串口是否见 `cross: rx ...`。
5. 过路口后高德 `hideCrossImage:` → 表上恢复原版式；串口可见 `#XH` 生效（无日志也可从画面确认）。
6. 若画面不对：看 iOS 上 `uiCrossImage` 是否非 nil（手机页有路口图 → 回调已触发）；看固件串口有无 `XERR,*`。

## 6. 记录

- 2026-12-31：效果图 `nav_cross_image_ui.html` 出三案（A 大箭头+车道带一起让位 / B 保留箭头只换车道带 / C 沉浸大图），
  用户选 **方案 A** 并要求一次性把固件 + iOS 都写完，一起真机验证。
- 2026-12-31：固件 `fig_cross.{h,c}`、gatt 路由与 `#XH`、guidance 复位清理、`navigate_lane3.c` 方案 A 卡片；
  iOS `CrossImageEncoder.swift` + `NaviBridge` 下发/收起 + pbxproj 注册。静态：`bin/figos lint navigate` 0 errors/0 warnings；
  PackBits 编解码用节点脚本闭环验证（flat 28800→448 B、worst 29025 B、边界 129 连重复/128 字面全通过）。
  按铁律助手未编译、未烧录、未提交，待用户本地编译两端后真机验收。
- 说明：固件不做距离阈值，**是否显示完全由高德的 show/hide 回调驱动**（手机发图即显示，`#XH` 即收起），
  避免与高德自身时机打架；所有会话结束路径（到达 `A` 后 `in_nav=false`、`C`、断开、UNPAIR）都会收起并释放位图。
- 2026-12-31 真机复验：图上下颠倒。原因：`CrossImageEncoder.renderRGB` 在 `CGContext.draw(cgImage)` 前又做了
  `translateBy(0,h)+scaleBy(1,-1)` 翻转，而直接位图上下文绘制 cgImage 本来顶行就在内存首行，结果被翻成底行在前。
  已去掉翻转；固件侧 `fig_image_draw_rgb565` / `fig_cross.c` 行序无需改动。
- 2026-12-31 性能优化（iOS 编码端，格式/固件不变）：原 `medianCut` 对 57600 像素反复排序、量化逐像素 16 色线性搜索、
  PackBits 逐字节 `Data.append`，后台编码约数百 ms。改为：medianCut 1/4 均匀采样建调色板；最近色按原色缓存查表；
  按用色频次重排调色板索引（常见色排到低索引）；PackBits 写预分配数组。编码预计 <30 ms，输出字节量不变。
  剩余耗时主要在 BLE 传输（5~10 KB，约 0.2~0.5 s），如需再快可考虑降分辨率/减色或两段式（先粗后细）。
- 2026-12-31 两段式提速：新增粗图 bulk **type=9**（100×64，16 色 4bpp+RLE，约 1~2 KB）先到先显示，随后 **type=8**
  全图 300×192 替换。固件 `fig_cross.c` 泛化 `decode_into(w,h)`：粗图解到 100×64 暂存 → 3× 最近邻放大到 300×192
  → 刷圆角 → 替换（HUD 绘制接口不变）；`fig_bt_gatt.c` 路由 type 8/9；`FIG_CROSS_COARSE_MAX_WIRE=8192`。
  iOS `CrossImageEncoder.encodePair()` 一次渲染同时出粗图（3×3 块平均下采样 100×64）与全图；`NaviBridge` 先入
  type=9 再入 type=8（bulkQ 按 FIFO 发，粗图先到）。`#XH`/复位仍清一张图，与段数无关。
- 2026-12-31 锁屏后不显示（诊断阶段）：后台定位已正确开启（`allowsBackgroundLocationUpdates=true` / `pausesLocationUpdatesAutomatically=false`，Info.plist 含 location/bluetooth-central/audio），编码器纯 CoreGraphics 不依赖前台 UIKit；联网核查高德官方文档/更新日志（V11.3.300）与社区资料：**未见任何「锁屏/后台不回调 showCrossImage」的官方声明或实测帖**，故不能预设 SDK 后台停发；改以 `[cross]` 日志判定实际断点（回调是否到达、image 是否 nil、编码/入队是否成功、后台是否被挂起）。`NaviBridge.mnCrossShow/mnCrossHide/sendCrossToWatch` 加 `[cross]` 诊断日志（前后台状态、图片尺寸、链路状态、编码与入队结果），后台收到图时 `beginBackgroundTask` 保活。待用户锁屏复验日志后决定是否改走「updateNaviInfo + 路线几何自绘路口示意图」（固件零改动，复用 bulk type=9/8）。

## 9. 2026-12-31 锁屏后不显示：逐段排查矩阵（仅 iOS 日志，固件不变）

按锁屏实测日志「走得最远的一段」定位断点，避免猜测：

| 段 | 日志位置 | 判定 |
|---|---|---|
| A SDK 回调 | `NaviSessionCallbacks.mnCrossShow/Hide` 入口 `[cross-cb] show bg=... hasImage=... main=... token=...` | 无 `[cross-cb]` → 高德锁屏后未调 `showCrossImage:`；有但 `hasImage=false` → SDK 给了 nil |
| B 主线程门控 | `[cross] show bg=... size=... ready=... verified=...` | 有 `[cross-cb]` 无 `[cross]` → `deliver` 主线程阻塞或 `acceptsCallback(token)` 拒绝 |
| C 编码与入队 | `[cross] bgTask=... remain=...` / `encode failed` / `skip` / `drop stale` / `queued coarse=... fine=... ok=...` | 有 `show size=WxH` 无 `queued` → 后台编码失败、链路未就绪或代次作废 |
| D BLE 后台写 | `BleLink.pump` / `sendBulk` 的 `[cross-ble] queued/idle/write` | 有 `queued` 无 `write` → 后台 `canSendWriteWithoutResponse=false` / backpressure / 主线程 `asyncAfter` 被挂起；见 `idle canWithout/needsResponse` |
| E 固件接收 | 串口 `cross: rx id=.. bytes -> vN` 或 `XERR,*` | 有 `write` 无 `rx` → 固件侧接收问题；有 `XERR` → 按原因修 |

本轮补齐 A/B 与 D 的日志缺口，并给 `[cross]` 加 `bgTask`/`backgroundTimeRemaining`；
同步更新 `ios/tests/ride-ble-parity/check.py` 的 `UIApplication` 测试桩以覆盖新增属性/方法。
仍保持 `[traffic]` 路况三级兜底改动未提交，待本轮一并编译验证。

### 离线诊断（手机无法连电脑时）

工程已有 `MapTraceReport` + `MapReportExportSheet`（设置页「地图显示问题」→「开始记录地图衔接」/「停止记录」/「分享衔接记录」），
输出 `Documents/MotoNav-Diagnostics/map-timing-*.json`（最长 10 分钟，2048 事件，仅数值/布尔，无坐标与图片）。
本轮把 `[cross-cb]` / `[cross]` / `[traffic]` 全部同步写入 `MapPipelineTrace.event`，并扩展 `MapTraceBuffer.allowed` 白名单，
于是**不连电脑也能用一份 JSON 判定 A~D 段**：
- `cross-cb-show` / `cross-cb-hide`（SDK 入口）、`cross-show` / `cross-hide`（主线程门控后）
- `cross-bgtask` / `cross-skip` / `cross-encode-failed` / `cross-drop` / `cross-queued`（编码与入队）
- `bulk-queued` / `bulk-write` / `bulk-backpressure` / `bulk-write-timeout` / `att-response`（type=9/8 的 BLE 写出）
- `traffic-cb` / `traffic-src` / `traffic-U` / `traffic-send` / `traffic-none`（路况一并验收）
E 段（固件是否解码成功）仍需串口 `cross: rx ...` / `XERR,*`；若 JSON 里 type=9/8 一笔 `bulk-write` 都没有即可直接判定手机侧问题。

## 10. 锁屏后前两次路口看不到大图：后台保活覆盖 BLE 传输（2026-12-31）

真机现象（模拟导航）：同一段路最开始两个转弯各触发一次大图，未锁屏能看到、锁屏看不到；
而锁屏状态下后续路口的大图又能出现。由此**排除**「高德 SDK 后台停发 showCrossImage」「BLE 后台不能写」
「固件不能解码显示」三类整体失效假设，问题收敛在「刚锁屏阶段」的时间窗。

定位到的确定缺陷：原 `sendCrossToWatch` 的 `beginBackgroundTask` 在 `sendBulk` 入队完成即 `endBackgroundTask`，
但 15~30 个分片真正写出需 0.2~0.5 s，且 `BleWritePacer` 超 6 包/20 ms 后靠 `DispatchQueue.main.asyncAfter`
调度下一波；刚锁屏时后台任务提前结束 / 主线程被短暂冻结，前 6 包之后的传输就卡住。

修复（仅 iOS，固件与 wire 格式不变）：
- `BleLink` 新增 `onCrossBulkFinished(type:id:)`，在 `noteBulkProgress` 检测到 type=8/9 队列已空时回调；
- `NaviBridge` 的 `crossBgTask` 改为**粗图 type=9 与全图 type=8 都真正写出后才结束**，含 10 s 兜底与
  expirationHandler；新图 / `#XH` / 复位会提前结束旧保活；加 `[cross] bg-done` 与 `cross-bg-done` 诊断事件。
- `BleWritePacer` 的 `asyncAfter` 保留在主线程：BleLink 的 `queue`/`bulkQ` 无锁，切到 global 队列会引入数据竞争；
  由后台任务覆盖整个传输窗口来保证主线程调度可执行，是最小风险解法。
- 同步补齐 `ios/tests/ride-ble-parity/check.py` 的 `BleLink` 测试桩（isReady/verified/sendBulk/回调属性）。

待用户 Xcode 重编 iOS 复验：锁屏前两次路口应能看到粗图→全图；若仍偶发，导出 JSON 看
`cross-queued` 与 type=9/8 `bulk-write` 的 seq 是否到最后一包、`cross-bg-done` 是否出现。
