# PLAN-046 锁屏时序诊断日志（T-177）

## 1. 背景与范围
依据 3 份 `map-timing-*.json`（65AC8E38、01CC015F、4738FFC2）与两端代码核查：
- 已由日志直接证实：`cross-cb-show` 为 0 时，iOS 编码/后台保活/BLE 分片/固件解码全链路均无输入；4738FFC2 在锁屏 143.4 s 后出现 `cross-cb-show(bg=True)` 并完整走通到 `cross-bg-done(gen=43)`，证明锁屏下 SDK 并非永久停发。
- 已由代码直接证实：iOS 无任何「锁屏禁止发大图」门控；`willResignActive` 只停 `AmapCaptureHost`/离线截图，不碰 `AMapNaviDriveManager`；固件 `'M'` 帧路由与 `fig__cross_feed` 解码为毫秒级，不构成 1~2 s 卡顿。
- 尚待验证：锁屏初期抑制 show 的条件 vs 那段路本身无放大图资源；锁屏瞬间「固件导航卡住 1~2 s」断在 iOS 主线程还是 BLE 链路。

本 PLAN **只增诊断日志与两个既有日志小项修正，不改任何业务逻辑**。

## 2. iOS 埋点（离线 `map-timing-*.json`）
| 事件 | 字段 | 触发点 | 用途 |
|---|---|---|---|
| `will-resign-active` / `did-enter-background` / `did-become-active` | `bg` | `MotoNavApp.swift` 生命周期 | 锁屏起点与后台/前台边界，与 `rendering-paused/resumed` 对齐 |
| `main-runloop-stall` | `ms` | `MapPipelineTrace` 10 Hz `.common` Timer，间隔 >100 ms 才记 | 证明锁屏瞬间主线程是否阻塞 1~2 s |
| `nav-info` | `step`、`icon`、`segRemain`、`routeRemain` | `NaviBridge.mnNaviInfo`（1 Hz） | 数值指纹：对齐不锁屏/锁屏两次是否经过同一路口 |
| `cmd-wire` | `tag`、`len` | `BleLink.pump()` 文本帧写出后；`tag` 1=`#XH` 2=`#p` 3=车道 4=电子眼/红绿灯 5=`C` 6=`#z` | 清图/引导/复位命令真正上线时刻 |
| `bulk-write`（type=8/9） | 原有字段 | `BleLink.traceBulk` 对 8/9 每片记录 | 路口图入队→首片→末片逐片延迟 |

附带修正：
- `MapTraceBuffer.append` 事件名正则放宽为 `^[a-z][A-Za-z0-9-]{0,39}$`，`traffic-U` 不再被归并成 `event`。
- `NaviBridge` 增 `crossBgDoneReported`，每代图只上报一次 `cross-bg-done`（此前每代重复 2 次）。
- `MapTraceBuffer.capacity` 2048 → 4096，避免长记录丢事件；白名单增 `step/icon/segRemain/routeRemain/ms/tag/len`（仅数值与布尔，不含坐标/图片/密钥）。

## 3. 固件埋点（`#LOG,1` → `#LG,` → iOS 远程日志）
- `fig_bt_gatt.c` 增 `bt_diag_cls()`（仅类别标签：`M-cross8` / `M-cross9` / `M-map3` / `M-bg5` / `M-splash7` / `#XH` / `#p` / `#v` / `#lane` / `#traffic` / `#z` / `#lights` / `C` / `P` / `text`）。
- `fig_bt_rx_push()`：仅在 RX 队列溢出时打 `BT DIAG rxq overflow t=… cls=…`；毫秒到达时间仍记在 `received_at`（不在 NimBLE host task 高频格式化，避免栈不足与日志洪泛）。
- `fig_bt_rx_pump()`：打 `BT DIAG t=… cls=… len=… wait=… cost=…`（毫秒时间戳、入队到处理的排队等待 ms、消息处理耗时 ms）。触发条件：关键类别（`M-cross8/9`、`#XH`、`C`、`#p`）全打；`M-map3` 每 1 s 一条；`wait>50 ms` 或 `cost>2 ms` 时额外打。`wait` 直接暴露帧循环被阻塞的时间。
- `os.c`：`fig_bt_pump()` 前后测耗时，>2 ms 单条 `BT PUMP slow %.2f ms`，并在既有 5 s 统计行附 `BT PUMP stats: … avg … max`。

所有 `ESP_LOGI` 经 `logring` 脱敏入环，打开 `#LOG,1` 后可用 iOS「远程日志」页面查看，无需连电脑。

## 4. 采集与判读
1. iOS「圆屏 → 显示与地图 → 打开小地图 → 地图显示问题」→ 开始记录；固件打开 `#LOG,1`（远程日志）。
2. 开始模拟导航，第一个路口图正常显示后立刻锁屏，保持锁屏直到亲眼看到后续大图恢复，再解锁停止并分享 `map-timing-*.json` + 远程日志。
3. 判读顺序：
   - 锁屏瞬间 `main-runloop-stall` 与固件 `BT DIAG wait` / `BT PUMP slow` 对齐 → 分清卡顿在 iOS 主线程还是固件帧循环；
   - 锁屏窗口内 `nav-info` 指纹与前台对照，确认同路段是否出现 `cross-cb-show` → 分清 SDK 抑制 vs 路段本身无图资源；
   - 恢复帧看 `cross-cb-show` → `cross-bgtask` → `cross-queued` → `bulk-write type=9/8` 逐片 → `cross-bg-done` 的时间差。

## 5. 文件与验收
- `ios/MotoNav/BleBulkWriteQueue.swift`、`BleLink.swift`、`MapFeeder.swift`、`MotoNavApp.swift`、`NaviBridge.swift`
- `HYC/components/figos/bt/fig_bt_gatt.c`、`HYC/components/figos/sys/os.c`
- 本 PLAN、`HYC/docs/移植记录/计划总表.md`（第 52 条）、根目录 `TASKS.md`（T-177）

静态：`git diff --check` 干净、全量 `bin/figos lint` 维持 3E/28W baseline、Swift 事件名/字段白名单与括号平衡核对通过、换行符未整体转换。按铁律未编译/未烧录/未提交。
