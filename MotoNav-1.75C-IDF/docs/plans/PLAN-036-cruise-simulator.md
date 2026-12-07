# PLAN-036 模拟巡航（沿已规划真实路线，App 内自建巡航数据源）

| | |
|---|---|
| **日期** | 2026-12-07 |
| **状态** | 方案确认（用户选项确认：复用已规划路线）→ 待实施 |
| **级别** | B（新增 iOS 模拟模块 + NaviBridge 小重构 + 规划页 UI 入口；**不改固件、不改 BLE 协议**） |
| **台账** | T-037 |

## 1. 目标与验收

导航有高德 SDK 的"模拟导航"可原地验证，巡航没有——因为高德的模拟导航必须基于一条已规划路线（有起终点才能沿线推进），而巡航是无目的地、跟定位走，SDK 不提供对应模拟。本方案在 App 内自建**模拟巡航**：复用规划页已规划好的真实路线（`MotorRoute`，坐标点串 + 累计距离），沿路线按模拟速度推进，把每个位置喂给 `onCruiseLocation`，从而跑完整巡航链路（App → BLE → 固件巡航仪表）。

**用户操作成本**：和模拟导航一样——在规划页规划一条路线，点"模拟巡航"按钮即可。**不用手输任何坐标点**，路名/车速/里程都跟着真实路线走。

验收标准：
- 规划一条路线 → 点"模拟巡航" → 板子进入巡航页（背景图 + 数据层），车速沿路推进，不用移动手机。
- `#v` 车速、`#CN` 道路名、`#CW` 前方预警、`#k` 限速牌（含超速红环）、`#JL` 里程时长全部出现且符合脚本。
- 模拟期间不产生地图抓取流量（精简仪表不显示地图）。
- 点"结束巡航"后完全回到首页，无残留命令、无假数据污染真实巡航。
- 真实巡航（点"开始巡航"）行为零回归。
- 用户本地 Xcode 编译 + 烧录验证（助手按约定不编译）。

## 2. 现状：巡航 5 类数据的来源与可注入性

| 数据 | 固件命令 | App 现有来源 | 模拟策略 |
|---|---|---|---|
| 车速 | `#v,kmh` | `onCruiseLocation` 的 `l.speed` | 构造假 CLLocation 喂 `onCruiseLocation` |
| 位置 / 小地图 | `#p,...` | `onCruiseLocation` 坐标 → `MapFeeder.onLocation` | 同上；**模拟时关闭地图抓取**（见 §4） |
| 道路名 | `#CN` | 上面的坐标 → `CLGeocoder` 反查 | 复用现有反查，喂路线上的真实坐标得真实路名 |
| 前方预警 | `#CW` | 高德 `updateCruise*Info` 回调 → `onCruiseItems` → `sendCruiseWarning` | **直接组命令**（高德设施对象只读，无法构造） |
| 限速牌 | `#k,limit,dist` | 高德设施 + `trackCamera`/`updateCamDist` | 直接组命令，距离按脚本递减 |
| 里程 / 时长 | `#JL,米,秒` | 高德 `updateCruiseInfo` 回调 | 直接组命令，按路线进度累加 |

**关键结论**：`onCruiseLocation(_ l: CLLocation)` 是现成入口，喂它一个假 CLLocation 就能同时驱动车速 + 位置 + 道路名 3 类数据。剩下 3 类因为高德回调不可控，走直接组 BLE 命令。

## 3. 现成可复用的资产（已核实）

| 资产 | 位置 | 用途 |
|---|---|---|
| `MotorRoute` | `WebMotor.swift:47` | `points`(MotorPoint 串) + `cum`(累计米) + `coords`，网页路线规划产物 |
| `RouteShape.at(_:)` | `RouteGeometry.swift:22` | 按累计距离在折线上插值取点（WebMotor 模拟导航就用它推进） |
| `RouteShape.bearing(_:_:)` | `RouteGeometry.swift:19` | 由相邻两点算航向角 |
| `MapGeo.gcjToWgs` | `MapGeo.swift:50` | **GCJ-02 → WGS-84**（关键：路线点是高德坐标，喂 `onCruiseLocation` 前必须反转换，否则 `wgsToGcj` 二次转换导致路名偏移） |
| 模拟速度档位 | `NavigationSpeed` | 复用规划页已有的档位选择器（机动车 60/100/120） |

**坐标系链路**：`MotorRoute` 点 = GCJ-02 → `gcjToWgs` → 造 WGS-84 的 CLLocation → `onCruiseLocation` 内部 `wgsToGcj` → `MapFeeder`（GCJ-02，与地图一致）；`CLGeocoder` 反查用**原始 WGS-84**（和真实定位回调完全一致）。

## 4. 方案设计

### 4.1 新增 `ios/MotoNav/CruiseSimulator.swift`

职责：持有当前模拟路线，按模拟速度推进，构造假 CLLocation 喂 `onCruiseLocation`，并注入高德回调拿不到的 3 类命令。不碰 NaviBridge 状态机。

```swift
final class CruiseSimulator {
    static let shared = CruiseSimulator()
    private var timer: Timer?
    private var route: MotorRoute?          // 保留引用以取 points
    private var shape: RouteShape?           // at() 取点 + bearing() 航向
    private var progress = 0.0               // 沿路线的累计米数
    private var lastTick = 0.0
    private var elapsed = 0.0                // 模拟时长（秒）
    private(set) var running = false
    var speedKmh = 60                        // 由规划页档位传入

    static let limit = 80                    // 假限速：100/120 档触发超速红环
    static let warnings = ["前方学校 300米", "前方急弯 200米", "前方测速 500米"]
    private var lastCamDist = -1, lastJL = "", lastWarn = ""
    private var warnIdx = 0, lastWarnAt = 0.0
}
```

**`start(_ route:speedKmh:)`**：存 route、`shape = RouteShape(points: route.points)`、`progress = 0`、`elapsed = 0`、`speedKmh` 入参，`running = true`，起 0.3s 重复 Timer。虚拟测速点里程 = `route.cum.last! * 0.6`（路线 60% 处）。

**`stop()`**：`timer?.invalidate()`、`running = false`、清 route/shape。`#k` 清除由 NaviBridge 的 `stopCruise()` 统一 `resetState()` 处理（不发残留）。

**`tick()` 每 0.3 秒**（与真实定位频率一致）：
1. `dt = now - lastTick`；`progress += speedKmh/3.6 * dt`，到路线终点则夹在 `total` 并停推进（发一次"到达终点"文案）。
2. `let p = shape.at(progress)`（GCJ-02）；航向 `heading = shape.bearing(prevP, p)`（首点用下一目标点）。
3. `let w = MapGeo.gcjToWgs(p.lat, p.lng)` → 构造 CLLocation：
   ```swift
   CLLocation(coordinate: CLLocationCoordinate2D(latitude: w.lat, longitude: w.lng),
              altitude: 0, horizontalAccuracy: 10,   // 必须在 0~100，否则被 onCruiseLocation 丢弃
              verticalAccuracy: 10, course: heading,
              speed: Double(speedKmh)/3.6,           // m/s，固件那边 ×3.6 还原
              timestamp: Date())
   ```
4. `NaviBridge.shared.onCruiseLocation(loc, feedMap: false)` —— 一路带出 `#v` / 位置 / `#CN`。
5. 里程时长：`let jl = "#JL,\(Int(progress)),\(Int(elapsed))"`，去重后发（elapsed 每 0.3s 变 → 实际每整数秒发一次）。
6. 限速牌：虚拟测速点 dist = `Int(max(0, camAt - progress))`；dist > 0 发 `#k,80,dist`（去重），dist=0 发一次 `#k`。100/120 档车速 > 80 → 固件画超速红环。
7. 预警：每 8 秒轮换一条 `#CW,前方…`（去重后发）。
8. App 侧 `navi.cruiseRaw` 写脚本摘要（进度/速度/已发数据），便于观察。

### 4.2 修改 `ios/MotoNav/NaviBridge.swift`（小重构 + 2 个入口）

**(a) 抽公共状态函数**：把 `startCruise()` 里的状态设置部分（发 `#z,1`、`cruising = true`、`resetState()`、`info`、`setPrecise(true)`、`cruiseRaw`、去重状态清零）抽成 `private func enterCruiseState()`。原 `startCruise()` 保留 `attach()` / `manager.detectedMode = .cameraAndSpecialRoad` / `arrival.beginCruise()`，只把公共部分替换为调用 `enterCruiseState()`。**真实巡航逻辑等价，不减功能。**

**(b) 新增模拟入口**：

```swift
/// 模拟巡航：沿一条已规划的真实路线推进；不 attach 高德引擎、不写轨迹、不启动停车计时器
func startCruiseSimulation(route: MotorRoute, speedKmh: Int) -> String? {
    if navigating || NavigationCoordinator.shared.navigationActive { return "导航中不能开模拟巡航" }
    if cruising { return nil }
    guard route.points.count >= 2, route.cum.count == route.points.count else { return "路线数据不完整" }
    resetState()
    enterCruiseState()                    // #z,1 + 状态
    info = "模拟巡航中"
    CruiseSimulator.shared.start(route, speedKmh: speedKmh)
    return nil
}
```

**不 attach 高德引擎**：避免真实 `updateCruiseInfo` 回调和假数据打架；也意味着**不需要高德 Key**（模拟巡航本身不消耗 Key 配额，规划路线仍按原流程用 Key）。

**(c) 结束**：复用现有 `stopCruise()`（`endCruiseQuietly` → `#z,0` + 发 `C` 重置），额外调 `CruiseSimulator.shared.stop()`。`endCruiseQuietly` 里的 `manager.detectedMode = .none` 对未 attach 的 manager 无害。

**(d) `onCruiseLocation` 加开关**：签名改为 `func onCruiseLocation(_ l: CLLocation, feedMap: Bool = true)`，仅 `MapFeeder.shared.onLocation(...)` 那一行受 `feedMap` 控制。默认 true，真实巡航零影响；模拟传 false，不抓图、不发地图块。车速、`#v`、`#CN` 照常走。

### 4.3 修改 `ios/MotoNav/IndependentRouteView.swift`（规划页入口）

在"模拟设置"区（`simulationSettings`，就是现有"模拟导航"按钮所在的 DisclosureGroup）里，紧跟"模拟导航"按钮加一个：

```swift
PillButton(title:"模拟巡航",color:.orange.opacity(0.8),enabled:ready){beginCruiseSim()}
```

```swift
private func beginCruiseSim() {
    guard ready, let route = selectedRoute else { model.message="请先规划一条网页路线"; return }
    if let err = navi.startCruiseSimulation(route: route, speedKmh: model.simulationSpeed) { model.message = err }
}
```

**入口范围说明**：`selectedRoute` 只在**网页路线模式**（非驾车 SDK / 非官方骑行）有值——这是唯一能拿到坐标点串的模式，模拟巡航依赖它。驾车/骑行 SDK 路线没有可取的点串，故按钮用 `ready` 控制（其中已含 `selectedRoute != nil` 分支对网页模式成立）。用户想测模拟巡航时用网页路线规划即可（和网页模拟导航同一条路线）。

**主页巡航卡片**（`ContentView.swift`）不变：仍只有"开始/结束巡航"。模拟中卡片状态显示"模拟巡航中 · N km/h"，点"结束巡航"统一收尾（走 `stopCruise()` 停模拟器）。

## 5. 决策点（实施时按此默认，用户可改）

| 项 | 默认 | 说明 |
|---|---|---|
| 到终点后行为 | 停在终点并提示"模拟巡航到达终点" | 不自动循环，避免假数据无限刷；用户可手动结束 |
| 模拟速度 | 规划页档位，**强制机动车档归一化**（60/100/120，默认 60） | 巡航是汽车场景、仪表是汽车仪表；即使规划页选自行车模式也按机动车档跑，100/120 触发限速红环 |
| 假限速值 | 80 km/h | 固定，虚拟测速点设在路线 60% 处 |
| 预警间隔 | 每 8 秒轮换 | 3 条预设循环 |
| 起点定位依赖 | 无 | 路线自带坐标，不依赖手机当前定位、不需等 GPS |

## 6. 明确不做的事

- **不改固件代码、不改 BLE 协议**：所有命令都是现有 `#z/#v/#CN/#CW/#k/#JL`，固件无需改动。
- **不构造高德对象**：`AMapNaviTrafficFacilityInfo`、`AMapNaviCruiseInfo` 只读，无法注入；预警/限速/里程用直接组命令。
- **不写轨迹**：`RideRecorder` 在模拟模式不 start（与"模拟导航不记录"一致）。
- **不启动 `cruiseIdle`**：避免低速段触发"停车 10 分钟自动结束"。
- **不触发地图抓取**：`feedMap: false`，精简仪表本就不显示地图，省 BLE 流量和手机电量。
- **不做 XCTest**：这是运行时行为，靠 App 界面 + 板子显示验收。

## 7. 风险与对策

| 风险 | 对策 |
|---|---|
| GCJ-02/WGS-84 混用 → 路名偏移 | 路线点先 `gcjToWgs` 再喂 `onCruiseLocation`；`CLGeocoder` 用反转换后的 WGS-84 |
| `horizontalAccuracy` 超范围被丢弃 | 固定设 10 |
| 抽 `enterCruiseState()` 改动真实巡航 | 只搬状态设置，不动 `attach()` / `detectedMode` / `arrival`；对照 diff 逐行核 |
| 模拟残留命令污染真实巡航 | `stopCruise()` 统一停模拟器 + `resetState()` 清去重状态 + 发 `C` 重置固件 |
| `#k` 距离递减碰真实状态 | 模拟只发命令，不碰 `camLimit`/`camLat`/`camLng` 等真实变量 |
| 网页路线才可取点 | 按钮 `enabled` 限定 `ready`，并提示用户用网页路线 |

## 8. 验收清单（用户执行，助手不编译）

- [ ] Xcode 编译通过（iOS target）
- [ ] 规划一条网页路线 → 点"模拟巡航" → 板子进巡航页，车速按档位沿路推进
- [ ] 100/120 档车速触发限速牌 80 的超速红环
- [ ] 道路名牌显示沿途真实路名（随路线推进刷新）
- [ ] 前方预警每 8 秒轮换一条；`#JL` 里程/时长持续累加
- [ ] 模拟期间 App 不显示地图下载、板子不发地图块
- [ ] 到终点停在终点并提示，点"结束巡航"→ 回首页
- [ ] 再点真实"开始巡航"行为正常，无残留假数据
