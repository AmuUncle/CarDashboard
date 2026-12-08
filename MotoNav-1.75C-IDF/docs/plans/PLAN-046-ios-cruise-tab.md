# PLAN-046 iOS App：轨迹页改巡航页 + 巡航界面控制

> 状态：**已确认，实施中**（用户已拍板 4 项决策）
> 关联：PLAN-042（布局 #LAYOUT）、PLAN-045（背景套系 #BG）、T-061~T-064
> 范围：iOS App（`ios/MotoNav/`）+ 固件协议层小改动（新增 `#BG?` / `#LAYOUT?` 查询命令）

## 决策（用户 15:12 确认）

| # | 决策点 | 结论 |
|---|---|---|
| 1 | 轨迹历史入口 | **完全删除 UI 入口**（后台仍静默记录，App 内不可查看）；`showRides` / `RideHistoryView` / `ridesTabContent` / `monthRideSummary` 一并清理 |
| 2 | 跨启动状态记忆 | **UserDefaults 记住**上次背景/布局选择；ACK 到达时校正 |
| 3 | 未连接圆屏时控件 | **禁用 + 提示**「连接圆屏后可切换」 |
| 4 | 背景套数上界 | **固件加 `#BG?` 查询命令**：回 `BG,n,count`（当前值 + 套数），App 读回后动态更新上界，不再硬编码；`#LAYOUT?` 同理回 `LAYOUT,n`（布局数固定 2，不需 count） |

## 一、需求

1. **去除** iOS App 主界面的「轨迹」大界面（tab 1）。
2. **新增**「巡航」大界面（占用原 tab 1 位置），**开始巡航 / 结束巡航**入口从导航页迁入此处。
3. 巡航界面增加「巡航界面控制」卡片，目前包含**背景图切换**（2 套）与**布局切换**（2 种）。

## 二、现状（调研结论）

### 2.1 Tab 结构
`ContentView.swift`：
- `TabSpec`（859-864）：`count=4`，titles `["导航","轨迹","圆屏","我的"]`，icons `["location.north","map","circle.circle","person"]`。
- `tabButton()`（731+）与 `railButton()`（776+）按 `page` 索引取 titles/icons/fillIcons/accent；`AppTheme.tabAccents` 四项同色。
- `pages(wide:)`（159-196）：`page==0` 导航、`page==1` `ridesTabContent`、`page==2` `deviceTabContent`、`else` 设置页。宽屏分支右列有 `GlassChip("导航轨迹"){page=1}`。

### 2.2 轨迹页（要删）
- `ridesTabContent`（201-262）：大标题「轨迹」+ 本月统计（`monthRideSummary` 264-270）、记录中卡片、最近一次 `RideFeatureCard`、更早列表 `RideListRow`。
- `showRides` sheet（29、70）：`RideHistoryView` 全量历史。
- `RideRecorder`（后台真实导航/巡航自动写轨迹）**与 UI 无关**，删 tab 不影响记录。

### 2.3 巡航入口（要迁）
- `cruiseCard`（646-665）：标题、`PillButton`（`navi.cruising ? stopCruise() : startCruise()`）、`cruiseNote` 错误提示、`ridePlanNotice` 抢占提示。
- 当前显示在 `page==0`（宽屏左列、窄屏 VStack 各一处，共 2 个引用）。

### 2.4 控制命令接口（已存在，缺 UI 与回显）
- `NaviBridge.swift:1007` `sendCruiseLayout(_:)` → `#LAYOUT,0/1`（钳制 0..1）。
- `NaviBridge.swift:1013` `sendCruiseBg(_:)` → `#BG,0/1`（钳制 0..1）。注释明确写「App UI 入口后续接」。
- 固件回 ACK：`LAYOUT,n` / `BG,n`（`Notifications.h` 发送）。
- **回显链缺口**：`MotoNavApp.swift:37` 的 `BleLink.onNotify` 分发里没有这两个 ACK 分支；`Settings.deviceReply()` 对未知消息 `return false`（Settings.swift:414），不会吞掉，但也没有处理 → ACK 被静默丢弃。App 无法知道固件当前背景/布局值。

## 三、设计

### 3.1 Tab 替换（需求 1+2）
`TabSpec` 第 1 项原地替换，tab 数量仍为 4（不破坏 `tabAccents` 与底栏布局）：
| 项 | 原 | 新 |
|---|---|---|
| titles[1] | 轨迹 | 巡航 |
| icons[1] | `map` | `speedometer` |
| fillIcons[1] | `map.fill` | `speedometer.fill` |

`pages(wide:)`：
- 删除 `page==1` 的 `ridesTabContent` 分支，改为 `cruiseTabContent`。
- `page==0` 两处 `cruiseCard` **删除**（入口只在巡航页，避免重复）。
- 宽屏右列 `GlassChip("导航轨迹"){page=1}` → `GlassChip("巡航控制"){page=1}`。

### 3.2 巡航大界面（需求 2）
新增 `cruiseTabContent`（放在原 `ridesTabContent` 位置）：
```
VStack(spacing 16) {
  大标题「巡航」+ 副标题「不设目的地，查看道路与车速」
  cruiseCard                    // 开始/结束（原样迁入，逻辑不变）
  cruiseControlCard             // 新增：背景 + 布局
}
```
- 顶部 semantically 与轨迹页一致（28pt heavy rounded + caption）。
- `cruiseCard` 内容不动，只换所在页；`startCruise` / `stopCruise` 逻辑零改动。

### 3.3 巡航界面控制（需求 3）
新增 `cruiseControlCard`：一个 `CardView`，两组 `.pickerStyle(.segmented)`（项目已多处使用，风格统一）：
```
背景图     [静态背景 | 夜景动图]     → navi.sendCruiseBg(0/1)
界面布局   [经典布局 | 新布局]       → navi.sendCruiseLayout(0/1)
```
- 绑定 `@ObservedObject var navi = NaviBridge.shared` 的 `@Published` 状态（见 3.4）。
- 未连接圆屏时 Picker 可点但发送无效果——加 `enabled` 由 `ble.verified` 控制，并显示灰色提示「连接圆屏后可切换」（沿用 `cruiseCard` 的禁用风格）。
- 点击即发命令；**不乐观更新本地状态**，等 ACK 回显（固件 NVS 持久化，ACK 是唯一权威值）。

### 3.4 ACK 回显链（新增）
1. `NaviBridge.swift`：加 `@Published` 状态：
   - `cruiseBgStyle = 0` / `cruiseBgCount = 2`（当前值 / 套数，后者由 `#BG?` 回包更新）
   - `cruiseLayout = 1`（与固件 NVS 默认值一致）
   - 启动时从 `UserDefaults` 读回上次选择（决策 2）；ACK/查询回包到达时更新状态并写回 `UserDefaults`。
   - 加 `func cruiseReply(_ kind: String, _ value: Int, _ count: Int = 0)` 供 App 层调用，`kind=="BG"` 时按 `count>0 ? min(count,...) : current` 钳制，`kind=="LAYOUT"` 时固定 0/1。
   - 加 `func queryCruiseDisplay()` 发 `#BG?` + `#LAYOUT?`，在巡航页 onAppear 与连接认证后调用（首次拿到固件权威值）。
2. `MotoNavApp.swift` 的 `BleLink.onNotify` 闭包里，`Settings.shared.deviceReply(msg)` 之后加：
   ```swift
   if p.first == "BG", p.count >= 2, let v = Int(p[1]) {
       let cnt = p.count >= 3 ? (Int(p[2]) ?? 0) : 0
       NaviBridge.shared.cruiseReply("BG", v, cnt); return
   }
   if p.first == "LAYOUT", p.count == 2, let v = Int(p[1]) {
       NaviBridge.shared.cruiseReply("LAYOUT", v); return
   }
   ```
3. 固件 `#BG?` 回 `BG,n,count`（`count = CruiseBgSets::COUNT`），`#LAYOUT?` 回 `LAYOUT,n`；复用现有 `pendingBgAck` / `pendingLayoutAck` 发送，不新增 NVS 变量。

### 3.5 轨迹数据（决策 1：全删 UI）
`RideRecorder` 后台记录逻辑不动；删除 `ridesTabContent` / `monthRideSummary` / `showRides` 状态与 sheet / `RideHistoryView` 入口。`RideHistoryView` / `RideDetailView` 等结构体本身保留（其他入口可能引用），只断开从主界面的入口。

## 四、决策点（均已确认，见文首决策表）

1. **轨迹历史入口**：完全删除 UI 入口，仅后台静默记录。
2. **跨启动状态记忆**：`UserDefaults` 记住背景/布局选择，ACK 到达时校正。
3. **控件禁用态**：未连接圆屏时禁用 + 提示「连接圆屏后可切换」。
4. **背景套数上界**：固件加 `#BG?`（`#LAYOUT?`）查询命令，App 读回当前值与套数动态更新。

## 五、改动清单

| 文件 | 改动 |
|---|---|
| `ContentView.swift` | `TabSpec` 第 1 项改巡航；`pages()` 删除 `cruiseCard`×2、轨迹分支改巡航分支、宽屏 chip 改名；删 `ridesTabContent` / `monthRideSummary` / `showRides` 状态与 sheet；新增 `cruiseTabContent` + `cruiseControlCard` |
| `NaviBridge.swift` | 加 `@Published cruiseBgStyle/cruiseBgCount/cruiseLayout` + UserDefaults 记忆 + `cruiseReply()` + `queryCruiseDisplay()`；`sendCruiseBg` 注释更新（第 1 套已是静态 bg4-2） |
| `MotoNavApp.swift` | `onNotify` 加 `LAYOUT,n` / `BG,n,count` ACK 分支 |
| 固件 `CommandReceiver.h` | 加 `#BG?` → `pendingBgAck = "BG,n,count"`；`#LAYOUT?` → `pendingLayoutAck = "LAYOUT,n"`（复用现有变量，Notifications.h 无需改） |

固件侧 `Notifications.h` / `DeviceContext.h` / NVS：**零改动**。

## 六、静态自检清单（实施后）

- [ ] `TabSpec.count` 仍 4，titles/icons/fillIcons 三项数组长度一致、`tabAccents` 不越界
- [ ] `pages()` 所有 `page==1` 分支指向巡航内容，无遗留 `ridesTabContent` 调用（或按决策 1 复用）
- [ ] `cruiseCard` 仅出现 1 处（巡航页），page 0 无残留
- [ ] `cruiseControlCard` 两个 Picker 绑定 `navi` 的 @Published 状态、调用对应 `send*` 方法
- [ ] `NaviBridge` 新增状态的 @Published 声明与 `cruiseReply` 钳制正确
- [ ] `MotoNavApp.onNotify` 的 ACK 分支在 `deviceReply` 之后、`p` 解析之后；`BG,n,count` 三参数解析正确
- [ ] 固件 `#BG?` / `#LAYOUT?` 分支在 `#` 兜底解析之前；复用现有 pending ACK 变量，格式与 App 解析一致
- [ ] UserDefaults 键名读写一致；ACK 校正时写回
- [ ] 已删除 `showRides` / `ridesTabContent` / `monthRideSummary` 所有调用点（无悬空引用）
- [ ] Swift 语法自检（`swiftc -parse` 或工程构建由用户执行），无未定义符号
- [ ] `git diff --check` 干净
- [ ] **不编译、不烧录**（用户约束；iOS 构建/运行由用户 Xcode 验收）

## 七、验收标准

1. App 底栏第 2 项为「巡航」，点进去看到「巡航」大界面，「轨迹」大界面消失。
2. 巡航页「开始巡航 / 结束巡航」按钮行为与原来在导航页时一致（能开能关、错误提示正常）。
3. 巡航页「巡航界面控制」两组控件能切换背景（静态 / 夜景图）与布局（经典 / 新布局），圆屏实际生效。
4. 重启 App 后控件状态反映固件当前值（先显示 UserDefaults 记忆，进巡航页或连接后发查询命令拿权威值校正）。
5. 主界面无「轨迹」入口；轨迹仍后台静默记录（数据不丢，App 不可查看）。
6. 导航页、圆屏页、我的页无回归。

## 六-B、实施记录

- 2026-12-08 用户确认 4 项决策（轨迹入口全删 / UserDefaults 记忆 / 未连接禁用 / 固件加查询命令），方案同步更新后实施。

## 八、回退方式

撤销 `ContentView.swift` / `NaviBridge.swift` / `MotoNavApp.swift` 三处改动即可回到改动前状态；固件侧无改动，无需回滚。

## 九、流水

- 2026-12-08 17:07 调研完成，方案落地待确认（T-065）。
