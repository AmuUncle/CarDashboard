# PLAN-063-iOS巡航界面长按车速模拟

日期：2026-12-10
状态：待验收（用户 2026-12-10 19:51 确认实施；19:58 首版完成；12-11 09:08 真机反馈「按钮无法长按」→ 手势方案修复，待重新编译验收）
级别：B（跨文件 / 新增函数 / 改 UI 结构 / 遥测闸门契约）
关联任务：T-086
相关既有方案：PLAN-011（GPS 遥测）、PLAN-052 / T-074（内置巡航模拟）

---

## 1. 目标与背景

在 iOS App 的巡航界面新增一个**长按车速模拟按钮**：

- 仅当**未导航、未开始巡航、且圆屏已认证**时可用；
- **按住**按钮持续加速（约 3 秒到 200 km/h 上限）；
- **松手**后速度自然滑行回落（约 8 秒从 200 回落到 0）；
- 模拟期间**真实遥测被闸门切断**（App 不再推真实 `#v`/`#GPS`），避免真实速度覆盖模拟值；
- 速度**回落到 0 后闸门自动恢复**，真实遥测立即续上（补一帧，不等 1s 心跳）。

### 验收标准
1. 导航中 / 巡航中，按钮置灰不可用；未连接圆屏也不可用。
2. 长按按钮，圆屏表盘速度平滑上升到 200 km/h 封顶（覆盖蓝/橙/红三档）。
3. 松手后速度平滑回落到 0，不跳变。
4. 模拟期间，手机物理移动/定位变化不会把表盘速度冲成真实值。
5. 回落到 0 后约 1 秒内，表盘恢复显示真实 GPS 速度（停车场景显示 NO SPEED 或 0 属正常）。
6. 与现有「开始模拟巡航」按钮互不干扰：任一模拟运行时，另一个不可启动。

### 讨论阶段已确认的决策
- **按钮定位**：独立新增，与 T-074「开始模拟巡航」按钮并存；两套互斥。
- **加减速手感**：中速——长按约 3 秒到顶，松手约 8 秒回落到 0。
- **速度上限**：200 km/h。

---

## 2. 现状分析

### 2.1 真实遥测链路（PLAN-011 / T-009）
`TelemetryReporter`（单例）在 `BleLink.isReady == true` 时由 `start()` 启动：
- 1Hz 前台 `Timer` + 定位回调 `handle(fix)` 双路径；
- 速度走 `#v,kmh`（变化 ≥1km/h 或 3s 心跳），位置走 `#GPS,...`（≥5m 或 3s 心跳）；
- 失效时 10s 一次 `#v,-1`。

切断真实遥测的关键点只有两处（都在 TelemetryReporter 内）：
- `evaluate(...)` 开头：现为 `if NaviBridge.shared.cruiseLocalSim { return }`
- `sendInvalid(...)` 开头：同上

未导航、未巡航状态下，其它 `#v` 发送点（NaviBridge 1168/1444、RideBridge 602、WebMotor 358）都在各自的导航/巡航回调里，**不会被触发**——所以新模拟期间只需挡住 TelemetryReporter 这两处即可。

### 2.2 现有内置巡航模拟（PLAN-052 / T-074）
`BuiltinCruiseSimulator` + `NaviBridge.cruiseLocalSim`：
- `startCruiseLocalSim()` 会**先自动进巡航**，跑固定梯形波（0→120→0，60s 循环），无手动交互；
- 闸门 `cruiseLocalSim` 同时挡真实遥测、真实 `#k`/`#CW`/`#JL`/路名反查；
- `stopCruiseLocalSim()` 停数据、`lastSpeedMsg=""`、`forceTick()` 补真实帧。

**结论**：这套语义绑死在"巡航"上，且是自动波形，不能满足"未巡航时可用 + 长按交互"，需要**独立的模拟器 + 独立的闸门标志**。

### 2.3 长按手势范式
`NaviScreen.swift:276` 已有先例：
```swift
.onLongPressGesture(minimumDuration: 0.6, pressing: { holding = $0 }) { ... }
```
`pressing` 闭包在手指按下时立即传 `true`、松开时传 `false`，正好驱动"按下加速 / 松手回落"。

### 2.4 按钮落点
巡航 Tab（`ContentView.cruiseTabContent` → `cruiseCard`，ContentView.swift:762-790）。现有两枚 `PillButton`（结束/开始巡航、停止/开始模拟巡航），新按钮追加在其下方。

---

## 3. 设计方案

### 3.1 新闸门标志
`NaviBridge` 新增：
```swift
@Published var speedSimActive = false   // 长按车速模拟进行中（含回落阶段）
```
生命周期：**按下即置 true → 速度回落至 0 才置 false**（回落阶段也算模拟中，闸门保持关闭）。

### 3.2 新模拟器 `SpeedSimulator`（独立文件）
单例，Timer 驱动（0.1s tick），状态机：

```
       按下              松手              速度到0
  [空闲] ─────→ [加速中] ─────→ [滑行回落] ─────→ [空闲]
                  │                 │
              每tick +accel*dt   每tick -decel*dt
              封顶 200km/h        到0后关闭闸门+补真实帧
```

参数（对应确认的"中速/上限200"）：
- `maxKmh = 200`
- `accel = 200/3 ≈ 66.7 km/h/s`（约 3 秒到顶）
- `decel = 200/8 = 25 km/h/s`（约 8 秒从顶回落）
- tick 间隔 `0.05s`（保证滑行平滑；dt 用 `systemUptime` 实测，防 Timer 抖动）
- 到顶后按住不放：速度保持 200，靠去重不重复刷屏。

每 tick：
1. 更新 `kmh`；
2. `NaviBridge.shared.applySpeedSimSpeed(kmh)` 同步 App 内 `uiSpeed`/`speedKmhNow`；
3. `v = "#v,\(kmh)"`，变化才 `BleLink.shared.send(v)`（去重，和 T-074 一致）；
4. 回落分支中 `kmh <= 0` → `finish()`。

对外 API：
- `func press()`：按下。置 `speedSimActive=true`、清计时基准、立即发首帧、起 Timer、进入加速态。
- `func release()`：松手。切到回落态（若已到 0 直接 finish）。
- `private func finish()`：停 Timer、`speedSimActive=false`、`lastSpeedMsg=""`、`TelemetryReporter.shared.forceTick()` 补真实帧、清 App 速度覆盖态。

### 3.3 闸门接入（切断真实遥测）
`TelemetryReporter.swift` 两处 guard 改为：
```swift
if NaviBridge.shared.cruiseLocalSim || NaviBridge.shared.speedSimActive { return }
```
（分别在 `evaluate` 与 `sendInvalid` 开头）

### 3.4 App 内速度同步
`NaviBridge.applyLocalSimSpeed` 的 guard 放宽为：
```swift
guard cruiseLocalSim || speedSimActive else { return }
```
（共用同一实现，避免两套写速度的逻辑）

### 3.5 互斥保护
- 按钮启用条件：`ble.verified && !navigating && !NavigationCoordinator.shared.navigationActive && !cruising && !cruiseSimulating && !rideNavigating && !speedSimActive(可按下)`。
- `NaviBridge.startCruise()` 与 `startCruiseLocalSim()` 开头：若 `speedSimActive` 则先 `SpeedSimulator.shared.cancel()`（直接 finish，恢复遥测）再继续——防止两套模拟并存。
- 反之新模拟 `press()` 时若 `cruiseLocalSim || cruiseSimulating` 则不启动（按钮已置灰，双保险）。

### 3.6 UI（ContentView.cruiseCard）
新增一枚长按按钮：
```swift
SpeedSimButton(
    active: navi.speedSimActive,
    speed: navi.uiSpeed,
    enabled: <3.5 的条件>,
    onPress: { SpeedSimulator.shared.press() },
    onRelease: { SpeedSimulator.shared.release() }
)
```
`SpeedSimButton` 为新增的小视图（放 ContentView.swift 或独立文件）：
- 用 `.onLongPressGesture(minimumDuration: 0.1, pressing: { pressing in ... })` 驱动：`pressing=true → onPress()`，`pressing=false → onRelease()`；
- 文案三态：空闲「长按加速模拟」/ 按住「加速中 · N km/h」/ 松手回落「滑行回落中 · N km/h」；
- 按钮内加进度条（按住时按 `kmh/maxKmh` 填充），视觉反馈加速/回落；
- 未满足启用条件时置灰，并显示原因提示（导航中/巡航中/未连接）。

数据流示意：
```
[长按按钮] → SpeedSimulator.press/release → #v,kmh → 圆屏表盘
                    │
                    └→ speedSimActive=true → TelemetryReporter 两处 guard 挡住真实 #v/#GPS
                                                    ↓ 速度回落至0
                                        finish() → speedSimActive=false → forceTick() 补真实帧
```

---

## 4. 改动清单（精确到文件/函数）

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/SpeedSimulator.swift`（新增） | 长按加速模拟器：状态机 + Timer + press/release/finish/cancel + 去重发 `#v` |
| `ios/MotoNav/NaviBridge.swift` | ① 新增 `@Published speedSimActive`；② `applyLocalSimSpeed` guard 放宽；③ `startCruise`/`startCruiseLocalSim` 开头取消速度模拟；④ 新增 `applySpeedSimSpeed`（或复用放宽后的 applyLocalSimSpeed） |
| `ios/MotoNav/TelemetryReporter.swift` | `evaluate` / `sendInvalid` 两处 guard 加 `speedSimActive` |
| `ios/MotoNav/ContentView.swift` | `cruiseCard` 追加长按按钮；新增 `SpeedSimButton` 视图 |
| `MotoNav-1.75C-IDF/docs/plans/PLAN-063-longpress-speed-sim.md` | 本方案文档 |
| `TASKS.md` | 新增 T-086 条目 |

**不改**：固件（板子照常收 `#v`）、BLE 协议、现有 T-074 模拟器逻辑、导航/骑行/网页摩托链路。

---

## 5. 风险与边界

1. **后台挂起**：App 进后台 Timer 被挂起，速度可能停在中间值、`speedSimActive` 卡在 true。
   - 处理：监听 `UIApplication.didEnterBackgroundNotification`，进入后台即 `cancel()`（finish 恢复遥测）。
2. **长按与 ScrollView 滚动冲突**：`onLongPressGesture(minimumDuration: 0.1)` 对短距离移动容忍，正常滚动列表不会误触发；按钮区域用 `.contentShape` 限定。
3. **去重导致真实帧被吞**：finish 时必须 `lastSpeedMsg=""` + `forceTick()`，否则回落前的模拟值 0 会被当成"未变化"挡掉真实帧。
4. **回落中途再次按下**：`press()` 应重置计时基准并从当前速度继续加速（不跳回 0），体验更自然。
5. **快速点按（未达 minimumDuration）**：`pressing` 仍会先 true 后 false，会短暂加速一点点再回落——可接受；若嫌抖，可把 minimumDuration 设为 0.25。
6. **双模拟器竞态**：靠 3.5 的双向互斥保证；`SpeedSimulator` 与 `BuiltinCruiseSimulator` 不会同时发 `#v`。

---

## 6. 实施步骤（每步一个静态验证点）

1. 新增 `SpeedSimulator.swift`，实现状态机/API/去重发送 → 自检：无语法错误、`BleLink.send` 调用点唯一。
2. `NaviBridge` 加闸门标志 + 放宽 guard + 互斥取消 → 自检：全文搜索 `speedSimActive` 覆盖所有切换点。
3. `TelemetryReporter` 两处 guard 接入 → 自检：`evaluate`/`sendInvalid` 均已挡，且 `forceTick` 路径不受影响。
4. `ContentView` 加按钮与 `SpeedSimButton` → 自检：启用条件完整、三态文案、progress 绑定。
5. 全项目静态自检：符号零残留、互斥双向、后台通知已注册、无重复 `#v` 发送点冲突。
6. 交用户 Xcode 编译 + 真机验收（助手不编译）。

---

## 7. 回滚方式

- 纯 iOS 侧改动，固件与 BLE 协议零变更；回退只需删除新增文件与相关改动。
- `speedSimActive` 默认 false，不写 NVS、不持久化；App 重启即回到真实遥测。
- 现有 T-074 模拟巡航入口完全保留，回滚不影响既有功能。

---

## 8. 实施记录（2026-12-10 19:58）

按方案实施完成，静态自检全过（括号平衡、符号零残留、工程登记 4 处齐全、diff 干净、闸门闭环顺序正确）。方案外的必要补全：

1. **Xcode 工程登记**：本项目 `project.pbxproj` 是传统 PBXGroup（非同步组），新增 `SpeedSimulator.swift` 必须手动登记 PBXBuildFile / PBXFileReference / Group children / Sources build phase 四处，否则编译报「类型未定义」。用 ID `7A0C1E2F3B4D5A6B7C8D9F01`(build) / `...9F02`(fileref)。
2. **`applySpeedSimSpeed` 冗余已删**：模拟器直接复用放宽后的 `applyLocalSimSpeed`（guard 改为 `cruiseLocalSim || speedSimActive`），不留重复函数。
3. **`tick()` 内加状态守卫**（双保险）：模拟进行中若进入导航/巡航，立即 `cancel()` 收尾，避免模拟 `#v` 与导航侧 `#v` 打架——不依赖外部调用 cancel。
4. **后台通知 token 强持有**：`addObserver(forName:)` 返回的 token 必须存到 `bgObserver` 属性，否则 ARC 立即释放、后台取消静默失效（与 AmapCaptureHost/BleLink 写法一致）。
5. **按钮启用条件**不含 `speedSimActive`：滑行回落期间仍可按住再次加速；导航/巡航/未连接才置灰，统一由 `NavigationCoordinator.navigationActive` 覆盖骑行/独立导航。

改动文件：`SpeedSimulator.swift`(新)、`NaviBridge.swift`、`TelemetryReporter.swift`、`ContentView.swift`、`project.pbxproj`、本文档、TASKS.md。固件与 BLE 协议零改动。

## 9. 修复记录：按钮无法长按（2026-12-11 09:08）

真机反馈「按钮无法长按」。根因是**手势 API 语义用错**，不是闸门/模拟器逻辑问题：

- `onLongPressGesture(minimumDuration:pressing:perform:)` 的语义是「按够时长触发**一次**动作」，`perform` 闭包执行后手势即完成、`pressing` 收到 `false`。首版用 `minimumDuration: 0.1` + 空 `perform`，结果按住 0.1s 就自动 `release()`，表现为按下即回落、无法持续加速。
- 项目里 `NaviScreen.endButton` 用同 API 没问题，是因为它本就是「长按 0.6s 执行一次结束」语义——与「持续按住」需求不同。

**修复**：`SpeedSimButton` 改用 UIKit `UILongPressGestureRecognizer`（`.began`=按下加速 / `.ended/.cancelled/.failed`=抬手回落），通过新增 `SpeedSimGestureHost: UIViewRepresentable` 挂在按钮 overlay 上：
- `minimumPressDuration = 0.12`：避免正常滚动误触发；
- `cancelsTouchesInView = false` + `gestureRecognizer(_:shouldRecognizeSimultaneouslyWith:) = true`：按钮区域仍可滚动列表；
- 手势挂在 UIView 上，`press()` 改 `navi` 的 @Published 触发 SwiftUI body 重算**不会**打断手势（ Coordinator 持 vm）；
- 三态文案的「按住中」改由本地 `@State held` 驱动（onPress/onRelease 里翻转），UI 状态与手势状态解耦。

仅改 `ContentView.swift`（删旧手势 + 加 `SpeedSimGestureHost`）。静态自检：旧的 `onLongPressGesture` 已无实际调用、`@objc` selector 合法、import 齐全、括号平衡、diff 干净。

## 10. 待用户验收（Xcode 编译 + 真机）

- [ ] 编译通过（重点看 SpeedSimulator 工程登记是否生效）
- [ ] 未导航/未巡航/已认证时长按按钮可用，其余状态置灰
- [ ] 按住约 3s 加速到 200km/h 封顶，表盘平滑上升
- [ ] 松手约 8s 自然滑行回落到 0，不跳变
- [ ] 模拟期间手机移动不冲掉模拟速度（闸门生效）
- [ ] 回落到 0 后约 1s 内恢复真实 GPS 速度
- [ ] 与「开始模拟巡航」互斥；按模拟时切导航/进后台能自动恢复真实遥测
