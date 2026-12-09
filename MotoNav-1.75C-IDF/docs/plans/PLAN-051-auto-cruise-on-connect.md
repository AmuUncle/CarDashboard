# PLAN-051 连接圆屏成功后自动进入巡航（带开关，默认开）

> 状态：**已实施，待用户验收**（2026-12-09 10:26 用户确认「按方案改，开始改」；未编译）
> 实施记录：仅改 2 个 iOS 文件（`Settings.swift` + `ContentView.swift`），固件零改动。四处改动：① `Settings` 加 `autoCruiseOnConnect`（key `auto_cruise_on_connect`，默认开）② body 顶层 `.onChange(of: ble.verified)` 调 `autoEnterCruiseIfNeeded()` ③ 新增 `autoEnterCruiseIfNeeded()` 方法 ④ `cruiseControlCard` 加 Toggle（未连接可切）。静态自检全过（keysMissing 存在/ Swift6 self./ iOS15 onChange 14+/ diff 干净）。未编译未烧录，待用户 Xcode build 验收。
> 关联：T-073（待建）；巡航链路 PLAN-036 / PLAN-046；停车自动结束见 T-044 分析
> 范围：仅 iOS App（`ios/MotoNav/`）；固件零改动
> 性质：B 级（改连接回调 + 新增开关 + 自动切页）

## 一、需求与已确认决策

用户原话：「连上固件连接 app 成功过后，立马自动进入巡航，但是巡航界面增加开关，默认开」。

AskUserQuestion 确认的两项决策：
1. **巡航含义** → 选「启动巡航并切页」：真正调 `startCruise()`（高德引擎 + 圆屏进巡航页 + 上报车速），同时 App 自动切到「巡航」tab。
2. **重连处理** → 选「每次连上都自动进」：只要开关开着，每次 `verified` false→true 都触发（含后台省电断连后回前台重连）。

## 二、现状调研结论

| 事项 | 结论 | 代码位置 |
|---|---|---|
| 连接成功的权威信号 | `BleLink.verified` 由 false→true（圆屏发来认证 ACK 那一刻），App 已多处用它判断「已连接圆屏」 | `BleLink.swift:780-781` |
| 启动巡航 | `NaviBridge.startCruise()`：认领高德驾车引擎 → `enterCruiseState()` 发 `#z,1` 让圆屏进巡航 → 开定位/轨迹/停车计时。返回 `nil`=成功，否则错误原因 | `NaviBridge.swift:946-969` |
| startCruise 自带保护 | 导航中（`navigating` / `navigationActive`）返回错误不启动；已在巡航直接 `return nil` | `NaviBridge.swift:947-948` |
| 切页 | `page = 1`（巡航 tab），`page` 是 `@AppStorage("ui_selected_tab")` | `ContentView.swift:26` |
| 开关持久化范式 | `Settings` 里 `@Published var x: Bool = UserDefaults.standard.object(forKey:) as? Bool ?? true { didSet { ud.set(...) } }` | `Settings.swift:163/179/187`（musicHID/musicCover/idleLinkSave） |
| 关键挂载点 | 现有 `.onChange(of: ble.verified)` 挂在 `cruiseTabContent` 内（只在巡航 tab 渲染时存在）——**不能复用**，否则用户停在别的 tab 时不触发。必须挂 `ContentView.body` 顶层 | `ContentView.swift:216` vs `:70-104` |

## 三、设计

### 3.1 新增开关（`Settings.swift`）

仿 `idleLinkSave`，默认开：
```swift
/// 连接圆屏成功后自动开始巡航并切到巡航页（默认开）
@Published var autoCruiseOnConnect: Bool =
    UserDefaults.standard.object(forKey: "auto_cruise_on_connect") as? Bool ?? true {
    didSet { ud.set(autoCruiseOnConnect, forKey: "auto_cruise_on_connect") }
}
```
用 `object(forKey:) as? Bool ?? true` 而非 `bool(forKey:)`——后者 key 不存在时返回 false，与「默认开」冲突（工程既有范式一致）。

### 3.2 自动触发方法（`ContentView.swift`，新增私有方法）

```swift
private func autoEnterCruiseIfNeeded() {
    guard settings.autoCruiseOnConnect else { return }
    guard !settings.keysMissing else { return }   // 没高德 key 静默跳过：自动行为不弹 key 页打扰
    if navi.startCruise() == nil { page = 1 }      // 启动成功（或已在巡航）才切页
}
```
- `startCruise()` 内部已挡「导航中」「已巡航」，此处不再重复判断：
  - 导航中 → 返回错误字符串 → 不切页（导航不被抢占）
  - 已在巡航 → 返回 nil → 只切到巡航页看状态（合理）
- 高德 key 缺失 → 静默跳过（区别于手动点「开始巡航」时的 `needAmapKey()` 弹窗，自动行为不该弹）。
- 启动失败（引擎未就绪等）→ 静默跳过，不弹错误；用户可手动重试。

### 3.3 挂载触发（`ContentView.swift`，body 顶层 modifier 链）

在 body 顶层那串 `.sheet` / `.overlay` / `.onAppear` 附近（line 70-104 区间）加：
```swift
.onChange(of: ble.verified) { now in if now { self.autoEnterCruiseIfNeeded() } }
```
- 挂在 body 顶层 → 无论用户停在哪个 tab 都响应。
- 断连时 `verified` 被置 false（`BleLink.swift:278/663/699/717`），重连认证后再 true → 每次重连都触发，符合「每次连上都自动进」。
- App 冷启动时 `verified=false` → 自动重连成功变 true → 正常触发（`.onChange` 捕获值变化）。
- 连接动画（`ConnectSheetView` overlay）不受影响：自动切页发生在底层，动画 dismiss 后用户即在巡航页。

### 3.4 开关 UI（`ContentView.swift`，`cruiseControlCard` 顶部）

在「巡航界面控制」卡片里、`let linked = ble.verified` 未连接提示**之外**加一行 Toggle（本地偏好，未连接也可切）：
```swift
Toggle("连上圆屏自动进入巡航", isOn: $settings.autoCruiseOnConnect)
```
放在背景/布局两个 segmented 之前，作为第一项控制。

## 四、不动的部分

- 固件：零改动（`startCruise()` 发的 `#z,1` 是既有命令）。
- `startCruise()` / `stopCruise()` 内部逻辑：零改动，仅新增一个调用点。
- 巡航停车自动结束（连续停车 10 分钟，`CruiseIdleTimer`）：保持现状；自动进入巡航后同样受它约束。
- 连接动画、背景/布局/上传逻辑、自动重连策略：零改动。
- `cruiseTabContent` 里原有的 `.onChange(of: ble.verified) { queryCruiseDisplay() }`：保留，职责不同（拉固件权威背景/布局值），与新触发点并存不冲突。

## 五、边界场景

| 场景 | 行为 |
|---|---|
| 连接成功、开关开、无 key 问题 | 自动 `startCruise()` + 切巡航页 |
| 开关关 | 完全不触发，维持现状 |
| 导航中连上 | `startCruise()` 返回错误 → 不切页、不打扰，导航继续 |
| 已在巡航时重连 | `startCruise()` 返回 nil → 只切页，不重复启动 |
| 高德 key 没填 | 静默跳过（不弹 key 页），用户手动开时才提示 |
| 后台省电断连→回前台重连 | `verified` 再变 true → 再次自动进巡航（用户已确认选择） |
| 用户手动结束巡航后 App 不重连 | 不再自动进（只在 verified 跳变时触发） |
| 引擎未就绪 / attach 失败 | 静默跳过，不弹错误 |

## 六、自检项（实施后逐条核对）

- [x] `Settings.swift` 新增开关：默认值 `?? true`、didSet 写回 UserDefaults、键名两处一致
- [x] `autoEnterCruiseIfNeeded()` 用 `settings.autoCruiseOnConnect` + `settings.keysMissing` + `navi.startCruise()` 返回值判断
- [x] `.onChange(of: ble.verified)` 挂在 `ContentView.body` 顶层（不在 `cruiseTabContent` 内）
- [x] Toggle 在 `cruiseControlCard` 内、未连接禁用区之外，未连接也可切
- [x] 原 `cruiseTabContent` 的 `queryCruiseDisplay()` onChange 保留
- [x] Swift 6：闭包内引用实例成员显式 `self.`
- [x] iOS 15 兼容：未引入 16+ API（`.onChange(of:perform:)` 单参数闭包 iOS 14+ 可用）
- [x] 固件零改动；`git diff --check` 干净（仅无关的 LF/CRLF 提示）
- [x] **不编译、不烧录**（用户约束；Xcode build 由用户验收）
