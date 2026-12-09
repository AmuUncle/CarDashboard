# PLAN-052 固件去除 DEMO 改全真数据；模拟迁到 App（内置数据 + 巡航界面按钮）

> 状态：**实施完成，待用户验收**（2026-12-09 10:48 用户提出需求；10:55 确认三项决策；11:00 固件侧 DEMO 清理完成；13:10 App 侧内置模拟完成）
> 关联：T-074（待建）；固件 DEMO 源自 PLAN-037/040，App 现有沿路线模拟巡航源自 PLAN-036
> 范围：**固件 + iOS App 双端**；固件 6 处文件，App 约 4 处文件
> 性质：A 级（跨端、双向数据流改动、涉及删除既有功能）

## 一、需求与已确认决策

用户原话：固件去除 demo 模式改全真数据；模拟模式改到 App，巡航界面加模拟按钮，点击即发模拟数据，数据完全内置 App，模拟开始后手动点停止才停；模拟开始后切断 App 真实数据回调、全部展示模拟数据，关闭后立刻切回真实回调。

AskUserQuestion 确认的三项决策：
1. **开机行为** →「开机进首页」：`CRUISE_DEMO` 语义废弃，开机不再自动进巡航 DEMO；连上手机后靠 T-073 自动进巡航。
2. **模拟触发** →「自动进巡航再模拟」：点开始模拟时若未在巡航，先自动进巡航（发 `#z,1`），再发模拟数据。
3. **模拟内容** →「更真实的连续数据」：速度平滑加减速（0→120→60 循环），路名/预警按更长时间间隔轮换，观感像真实骑行（不照搬固件 DEMO 的 0~180 取模跳变）。

## 二、现状调研结论

### 2.1 固件 DEMO 的本质与全部触点
DEMO 是**固件本地用 `millis()` 造假数据**，每帧临时覆盖 8 个全局量、画完还原，BLE 真实值不受污染：
- `FirmwareConfig.h:16` `#define CRUISE_DEMO 1`
- `DeviceContext.h:161` `bool cruiseDemoOn = (CRUISE_DEMO != 0)`
- `NavigationPage.h:29-52` `CruiseDemoSnapshot` + save/restore；`:70-98` `applyCruiseDemo()`；`:101-114` `cruiseDemoShortPressArmed()` / `cruiseDemoToggle()`
- `NavigationPage.h:255-257,279` `drawCruiseDashboard()` 的 save→apply→restore 三行
- `DeviceControlRuntime.h:4` `cruiseModeFeedback`；`:32,38-42` 短按截获与提示清理；`:149` 提示条显示 DEMO/REAL
- `FunctionDeclarations.h:91-92` 两个函数声明
- `MotoNav.ino:260-264` `#if CRUISE_DEMO` 开机直接进巡航；`:450` stale 检测的 DEMO 例外
- 主循环 100ms 置脏处也有 `cruiseOn && cruiseDemoOn`（实施时全局搜索 `cruiseDemo` / `CRUISE_DEMO` 逐个清）

### 2.2 固件真实数据的 BLE 命令入口（App 模拟要发的就是这些）
`CommandReceiver.h`：`#v,speed`（`speedKmh/speedAt`）、`#k,limit,dist` / `#k`（清）、`#CN,road`、`#CW,warn`、`#JL,dist,dur`。真实模式下固件纯被动显示这 6 类命令。

### 2.3 App 真实巡航数据回调链（「切断真实回调」要切的就是这些）
| 数据源 | 命令 | 位置 |
|---|---|---|
| `onCruiseLocation`（手机定位） | `#v` + 触发 `refreshCruiseRoad` | `NaviBridge.swift:1105-1118`，由 `SearchService.swift:239` 定位回调驱动 |
| `refreshCruiseRoad`（CLGeocoder 反查） | `#CN` | `NaviBridge.swift:1122-1139` |
| `trackCamera` / `updateCamDist` | `#k` | `NaviBridge.swift:750-770` |
| `onCruiseItems`（高德设施回调） | `#CW` | `NaviBridge.swift:1153+`，由 `mnCruiseCams`/`mnCruiseFacility` 驱动（`:1505`） |
| `mnCruiseInfo`（高德巡航信息） | `#JL` | `NaviBridge.swift:1510-1519` |
| `TelemetryReporter`（1Hz 心跳） | `#v` / `#GPS` | `TelemetryReporter.swift:114-142` |

### 2.4 App 已有模拟巡航（保留，不动）
`CruiseSimulator.swift`：沿已规划 `MotorRoute` 推进、喂 `onCruiseLocation` + 直接组 `#CW/#k/#JL`，从 `IndependentRouteView.beginCruiseSim()` 进入。它依赖路线，不满足「完全内置」，本次**保留原样**，新增独立的内置模拟器，两者互斥（同一时刻只跑一个）。

## 三、设计

### 3.1 固件侧：彻底删除 DEMO（全真数据）

1. `FirmwareConfig.h`：删除 `#define CRUISE_DEMO 1` 及其注释（或保留宏但改 0 并注明废弃——**推荐直接删除**，避免残留宏被引用）。
2. `DeviceContext.h`：删除 `bool cruiseDemoOn`，代之以无状态（固件不再有数据源开关）。
3. `NavigationPage.h`：删除 `CruiseDemoSnapshot` / `cruiseDemoSaveLive` / `cruiseDemoRestoreLive` / `applyCruiseDemo` / `cruiseDemoShortPressArmed` / `cruiseDemoToggle` / `cruiseDemoStart` / `cruiseShownWarn`（若仅 DEMO 用）；`drawCruiseDashboard()` 删掉 save/apply/restore 三行（`:255,257,279`），直接按真实全局量画。
4. `FunctionDeclarations.h`：删除 `cruiseDemoShortPressArmed` / `cruiseDemoToggle` 声明。
5. `DeviceControlRuntime.h`：删除 `cruiseModeFeedback`；`controlBootTick()` 恢复**原夜景切换行为**（巡航页短按 BOOT 不再截获为数据源切换，`demoShort` 分支整体删除，提示条恢复 TOUCH LOCKED/UNLOCKED）；`:32,149` 相应清理。
6. `MotoNav.ino`：删除 `:260-264` 开机 `#if CRUISE_DEMO` 进巡航块；`:450` stale 条件去掉 `!(cruiseOn && cruiseDemoOn) &&` 前缀恢复全真检测；主循环 100ms 置脏的 DEMO 条件一并清理。

> 注意：`cruiseShownWarn`（T-047 预警/路名胶囊滚动复位）若被绘制层其它地方引用则保留，实施时 grep 确认后再删。

### 3.2 App 侧：新增内置模拟器 `BuiltinCruiseSimulator.swift`

新文件（参照 `CruiseSimulator.swift` 结构，注册 pbxproj 四处）。**不依赖路线、不依赖高德、不写轨迹**，纯 Timer 驱动一组内置数据，直接 `BleLink.shared.send()` 固件命令：

- 运行节律：0.3s Timer（与现有模拟巡航一致），`elapsed` 累加。
- **速度**：平滑梯形波——0→120 用 25s 匀加速、120→60 用 15s 减速、60→0 用 15s 减速、停 5s，循环（总周期 60s）；每 0.3s 发 `#v,kmh`，`uiSpeed`/`speedKmhNow` 同步为模拟值。
- **测速点**：固定限速 80，距离从 900m 按速度递减，`#k,80,dist`（10m 取整去重），到 0 后停 10s 再从 900 开始；超速时固件自动画红环（沿用既有逻辑）。
- **路名**：内置 3 条（深南大道 / 人民路 / 建设路），每 20s 轮换一次，发 `#CN,xxx`，同时给 App 内 `cruiseRaw` 提示。
- **预警**：内置 3 条（前方学校 300米 / 前方急弯 200米 / 前方测速 500米），每 12s 轮换，发 `#CW,xxx`。
- **里程/时长**：`elapsed` 累加，按平均速度估算里程，发 `#JL,dist,dur`（秒级去重）。
- `running` 状态、`start()` / `stop()`；**无自动停止条件**——只有用户手动点停止才停（决策 2 + 用户明确要求）。

### 3.3 App 侧：模拟期间切断真实回调（核心）

在 `NaviBridge` 加 `@Published var cruiseLocalSim = false`（内置模拟中），作为统一闸门。在 6 类真实数据出口的最前面加 `if cruiseLocalSim { return }`：

| 出口 | 处理 |
|---|---|
| `onCruiseLocation` (`:1105`) | 开头 `if cruiseLocalSim { return }`——同时切断 `#v`、`refreshCruiseRoad`、地图推送、cruiseIdle.onFix |
| `refreshCruiseRoad` (`:1122`) | 开头加（双保险，`onCruiseLocation` 已挡，但 CLGeocoder 异步回调在途时也要挡） |
| `updateCamDist` / `clearCamera` (`:760/766`) | 开头加——挡 `#k` |
| `onCruiseItems` (`:1153`) | 开头加——挡 `#CW` |
| `mnCruiseInfo` (`:1510`) | `guard !cruiseLocalSim` 加进 guard——挡 `#JL` |
| `TelemetryReporter.evaluate` (`:98`) | 开头 `if NaviBridge.shared.cruiseLocalSim { return }`——挡 `#v`/`#GPS` 心跳（**关键**：否则真实心跳会每 1s 覆盖模拟速度） |

> `onCruiseTick` (`:1141`) 的 `cruiseIdle.shouldStop()`：模拟期间**跳过停车自动结束**（`if !cruiseLocalSim && cruiseIdle.shouldStop()`），否则真实定位静止 10 分钟会把模拟中的巡航停掉，违背「手动停止才停」。

### 3.4 App 侧：启动 / 停止模拟（NaviBridge 两个方法）

```
func startCruiseLocalSim() -> String? {
    if navigating || NavigationCoordinator.shared.navigationActive { return "导航中不能开模拟" }
    if cruiseLocalSim { return nil }
    if !cruising, let err = startCruise() { return err }   // 决策 2：自动进巡航
    cruiseLocalSim = true
    BuiltinCruiseSimulator.shared.start()
    return nil
}
func stopCruiseLocalSim() {
    guard cruiseLocalSim else { return }
    BuiltinCruiseSimulator.shared.stop()
    cruiseLocalSim = false
    // 立刻切回真实：主动推一帧当前真实速度/位置，不等下一个 1s 心跳
    TelemetryReporter.shared.forceTick()
    if let loc = LocationService.shared.location { onCruiseLocation(loc) }
}
```
- `stopCruiseLocalSim()` **只停模拟、不结束巡航**（用户要求「关闭模拟后立即切回真实数据」，不是退出巡航）。
- 现有 CruiseSimulator 互斥：`startCruiseLocalSim()` 里若 `CruiseSimulator.shared.running` 先停掉；反之 `startCruiseSimulation()` 里若 `cruiseLocalSim` 先 `stopCruiseLocalSim()`。
- `TelemetryReporter.forceTick()`：把现有 `private func tick()` 改为内部 `forceTick()` 公开、`tick()` 调它（或在 reporter 加 `func forceTick(){ tick() }`）——恢复真实数据时立即补一帧，避免固件 5s 超时闪 NO SPEED。
- 与 `stopCruise()` 的关系：用户手动结束巡航时，若 `cruiseLocalSim` 为真，先 `stopCruiseLocalSim()` 再走原结束流程。

### 3.5 App 侧：巡航界面按钮（ContentView）

在 `cruiseCard`（`ContentView.swift:713+`）的「开始/结束巡航」按钮下方加一行模拟控制：
- 未模拟时：按钮「开始模拟巡航」（`cruiseLocalSim=false` 可用，导航中禁用），点击调 `navi.startCruiseLocalSim()`，错误写入 `cruiseNote`。
- 模拟中：按钮「停止模拟（切回真实）」（强调色），点击调 `navi.stopCruiseLocalSim()`。
- 模拟中在卡片状态行显示「模拟中 · xx km/h」（仿 `cruiseSimulating` 的橙色标识），与「进行中」区分。
- 未连接圆屏时禁用并提示（模拟数据要发给固件才有意义）。

### 3.6 状态清理与互斥矩阵

| 场景 | 行为 |
|---|---|
| 导航中 | 开始模拟被拒（提示「导航中不能开模拟」） |
| 未在巡航时点模拟 | 自动 `startCruise()` 进巡航，再开模拟 |
| 沿路线模拟巡航运行中 | 先停沿路线模拟，再开内置模拟（互斥） |
| 模拟中点结束巡航 | 先停模拟，再结束巡航 |
| 模拟中 App 断连 | 模拟继续跑（Timer 不依赖 BLE），重连后模拟数据继续发 |
| 停止模拟 | 停 Timer → 开真实闸门 → 立即补真实 `#v`/`#GPS` 一帧 |

## 四、不动的部分

- 固件真实数据链路（`#v/#k/#CW/#CN/#JL/#GPS` 的接收与显示）、CRC/分区/NVS/背景/布局/上传等全部零改动。
- 现有沿路线模拟巡航 `CruiseSimulator` + `IndependentRouteView.beginCruiseSim()`：保留原样，仅加互斥。
- `CruiseIdleTimer` 逻辑本体不改，只在 `onCruiseTick` 调用处加模拟跳过。
- T-073 自动进巡航、T-070/071/072 待验收项：本次不碰。

## 五、自检项（实施后逐条核对）

- [x] 固件全局 grep `CRUISE_DEMO` / `cruiseDemo` / `cruiseModeFeedback` / `demoShort` / `suppressTunnel` 零残留（main/app 全目录，仅历史 docs/plans 允许存在）
- [x] 固件 `drawCruiseDashboard()` 无 save/apply/restore，直接画真实全局量；stale 检测恢复无条件
- [x] `controlBootTick()` 短按恢复夜景切换（bootPoll 删第三参数），无 DEMO 截获；提示条恢复 TOUCH LOCKED/UNLOCKED
- [x] 固件侧额外：`cruiseShownWarn` 是 T-047 滚动复位状态（非 DEMO 专用），已保留且两处引用正常；真实数据链路 `#v/#k/#CW/#CN/#JL` 零改动
- [x] App 新增 `BuiltinCruiseSimulator.swift`（0.3s Timer、60s 梯形速度波、内置路名/预警/限速/里程、手动停止）已注册 pbxproj 四处
- [x] 6 类真实出口全部加 `cruiseLocalSim` 闸门（#v/#k/#CW/#CN/#JL + TelemetryReporter 心跳）
- [x] 额外补强：`TelemetryReporter.sendInvalid()` 也加闸门——方案原文只提 evaluate，但定位失效时 `#v,-1` 会把模拟速度清成 NO SPEED
- [x] `onCruiseTick` 模拟期间跳过 `cruiseIdle.shouldStop()`
- [x] 双向互斥：内置模拟 ↔ 沿路线模拟；结束巡航时先停模拟（`stopCruise` + `endCruiseQuietly` 双保险）
- [x] 停止模拟后立即补真实数据帧：`forceTick()` + `onCruiseLocation()`，且清空 `lastSpeedMsg` 防真实帧被上一帧模拟值去重挡掉
- [x] 按钮 UI：未模拟/模拟中两态、导航中禁用、未连接禁用并提示
- [x] Swift 6 逃逸闭包显式 `self.`；iOS 15 兼容（Timer/ProcessInfo/Foundation，未用 16+ API）
- [x] 颜色 RGB565（固件未改颜色逻辑）；`git diff --check` 干净
- [x] **不编译、不烧录**（用户约束；Xcode build + 固件 flash 由用户验收）
- [x] 波形数学模拟：0→120(25s)→60(15s)→0(15s)→停(5s)，最大 0.3s 跳变 2km/h，测速点 49.8s 走完，路名/预警按 20s/12s 轮换

## 六、验收要点（用户侧）

1. 固件烧录后不连手机开机 → 停首页（不再进巡航 DEMO）。
2. 连上手机自动进巡航（T-073）→ 显示真实数据。
3. 巡航界面点「开始模拟」→ 速度平滑变化、路名/预警/限速/里程都动；App 真实定位变化不再影响显示。
4. 点「停止模拟」→ 立即切回真实速度/位置（不等 1s）。
5. 模拟中点「结束巡航」→ 模拟先停、巡航结束。
6. 导航中点模拟 → 被拒并提示。
