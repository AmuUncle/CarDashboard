# PLAN：iOS 16 快照型小组件（巨魔未签名版）· T-137

日期：2026-12-26　级别：B　状态：已确认实施，待真机验收

## 1. 目标与范围

在当前 `MotoNav`（显示名 HYC，Bundle ID `com.u238zyc.hyc`）上新增 **1 个 WidgetKit 扩展 `MotoNavWidget`**，内含 **2 个纯快照型小组件**，用于验证「巨魔安装的未签名 IPA 能否加载 WidgetKit 扩展 + App Group 共享 + timeline 刷新 + 点击拉起主 App」整条链路：

| Widget | kind | 支持尺寸 | 快照内容 |
|---|---|---|---|
| 圆屏状态 | `HYCScreenStatusWidget` | systemSmall、systemMedium | 连接状态、圆屏名称、电量与充电标志、快照时间 |
| 行程摘要 | `HYCTripSummaryWidget` | systemMedium | 导航/巡航状态、目的地或路线摘要、剩余里程/时间、转向提示；无导航时显示天气摘要 |

明确不做：BLE 直连、后台定位、实时车速/逐秒转向、复杂配置页（IntentConfiguration）、iOS 16 锁屏 accessory 尺寸（系统小组件）。全部数据由主 App 写快照，Widget 只读；本轮只做主屏 systemSmall / systemMedium，锁屏 accessory 留待真机链路验证通过后再加。

## 2. 巨魔兼容约束（来自 TrollStore 官方与 issue #873）

1. 巨魔支持 iOS 14.0β2–16.6.1、16.7 RC(20H18)、17.0；**16.7 正式版和 17.0.1+ 不支持**。
2. TrollStore 1.0.6 起修复 app plugins，Widget 扩展可被系统加载（issue #76 已关闭、issue #873 有 iOS 15/16/17 实跑记录）。
3. **沙盒路径坑**：巨魔借用 GTA Tracker 证书，iOS 15/16 上 Widget 若声明了 unsandbox 类私有 entitlement，容器会被错指到 `PluginKitPlugin/{主App ID}`。规避方式：**Widget 扩展的 entitlements 只声明 App Group，绝不声明任何 unsandbox/私有 entitlement**，让 TrollStore 自动补 `com.apple.private.security.container-required = com.u238zyc.hyc.widget`。主 App 保持现有无 entitlements 状态（不改其沙盒）。
4. **App Group**：`group.com.u238zyc.hyc.widget`，主 App 与 Widget 双签同一 entitlements；同一 IPA 由巨魔统一重签，Team ID 一致。若真机读不到快照，按附录 A 排查。
5. **Bundle ID 不动**：主 App 仍为 `com.u238zyc.hyc`（高德 iOS Key 绑定它）；Widget 为 `com.u238zyc.hyc.widget`。

## 3. 数据与刷新设计

- 共享文件 `MotoNav/WidgetSnapshot.swift`（同时加入主 App 与 Widget target 的 Sources）：
  - `static let groupID = "group.com.u238zyc.hyc.widget"`
  - `struct WidgetSnapshot: Codable`：updatedAt(Date)、connected(Bool)、statusText、screenName、battery(Int?)、charging(Bool)、navigating(Bool)、cruising(Bool)、tripTitle、remainText、turnText、weatherText
  - `static func load() -> WidgetSnapshot?` / `static func store(_:)`：App Group `UserDefaults(suiteName:)` + JSONEncoder/JSONDecoder。
- 主 App 侧 `MotoNav/WidgetSnapshotStore.swift`：
  - 单例在 `MotoNavApp.init()` 末尾调用 `start()`。
  - 用 Combine 订阅 `BleLink.shared.objectWillChange`、`NaviBridge.shared.objectWillChange`、`Weather.shared.objectWillChange`，`throttle(for: .seconds(2), scheduler: DispatchQueue.main, latest: true)` 后构建快照。
  - 仅当编码后的数据与上次不同才写入 App Group 并调用 `WidgetCenter.shared.reloadTimelines(ofKind:)`（两个 kind 都刷新）；避免高频无意义刷新。
- Widget 侧 `MotoNavWidget/MotoNavWidgetBundle.swift`：
  - `@main struct MotoNavWidgetBundle: WidgetBundle`，内含两个 `Widget`。
  - Timeline 用 `StaticEntry` 单次 `Timeline(entries: [entry], policy: .after(Date().addingTimeInterval(300)))`，并在 `getTimeline` 里读取最新快照（系统刷新时也能拿到新数据）；点击用 `widgetURL(URL(string: "hyc://widget"))`（主 App `Info.plist` 已注册 `hyc` scheme）。
  - **诊断友好**：读不到快照时显示「尚未收到 App 快照 / 检查 App Group」，并显示快照时间 `HH:mm:ss`，便于真机判断是否真的刷新成功。
- 兼容 iOS 15/16：不使用 `.containerBackground`（iOS 17+），仅用纯 SwiftUI 背景色 + 系统 SF Symbols（仅用 iOS 15 已有符号）。

## 4. 工程改动清单

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/WidgetSnapshot.swift` | 新增，App Group 快照模型与读写（双 target 共用） |
| `ios/MotoNav/WidgetSnapshotStore.swift` | 新增，主 App 状态订阅与写入/刷新 |
| `ios/MotoNav/MotoNavApp.swift` | `init()` 末尾加 `WidgetSnapshotStore.shared.start()` |
| `ios/MotoNav/MotoNav.entitlements` | 新增，仅声明 App Group |
| `ios/MotoNav/Info.plist` | 不改（已有 `hyc` URL scheme） |
| `ios/MotoNavWidget/MotoNavWidgetBundle.swift` | 新增，WidgetBundle + 两个 Widget 定义 + Provider |
| `ios/MotoNavWidget/WidgetViews.swift` | 新增，两个小组件视图 |
| `ios/MotoNavWidget/Info.plist` | 新增，`NSExtensionPointIdentifier = com.apple.widgetkit-extension` |
| `ios/MotoNavWidget/MotoNavWidget.entitlements` | 新增，仅声明 App Group（不含私有 entitlement） |
| `ios/MotoNav.xcodeproj/project.pbxproj` | 新增 `MotoNavWidget` target、Sources/Frameworks/Resources、Embed Foundation Extensions、TargetDependency、Debug/Release 配置与 entitlements 引用 |
| `.github/workflows/ios-build.yml` | 打包末尾用 ad-hoc `codesign` 给主 App 与 Widget MachO 嵌入 `TROLLTROLL` + App Group entitlements，并输出 `codesign -d --entitlements` 校验 |
| `TASKS.md` | 登记 T-137 |

## 5. 真机验收清单（用户侧执行）

前提：iPhone iOS 16.0–16.6.1、已装巨魔 2.x 与持久性助手。

1. 编译：`xcodebuild -workspace ios/MotoNav.xcworkspace -scheme MotoNav -configuration Release -destination 'generic/platform=iOS' CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO DEVELOPMENT_TEAM= build`，或在 Xcode 选真机/Generic iOS Device 直接 Archive/编译；确认产物 `MotoNav.app/PlugIns/MotoNavWidget.appex` 存在。
2. 打包未签名 IPA（`ditto` + 清 `_CodeSignature` + `embedded.mobileprovision`），用巨魔安装；若覆盖升级，先确认 Bundle ID 一致，避免丢本地配置。
3. 桌面长按 → 添加小组件 → 搜 HYC，应出现「圆屏状态」「行程摘要」两项（本轮仅主屏，锁屏 accessory 尺寸不在范围）。
4. 打开主 App 并连接圆屏，等待 2~5 秒，回桌面查看：状态/名称/电量应与 App 内一致，且显示「快照 HH:mm:ss」。
5. 断开/重连圆屏（或切换导航/巡航），再次查看小组件是否更新；系统可能节流，必要时下拉刷新或切换小组件预览触发。
6. 点击小组件应拉起 HYC 主 App。
7. 若小组件空白或显示「尚未收到 App 快照」，按附录 A 抓信息反馈。

## 6. 风险与回退

- **App Group 在巨魔下失效**：若快照读不到，先按附录 A 补 widget 私有 container-required entitlement 验证；仍不行则移除 App Group 依赖，改用 URL scheme 传参或文件共享降级（不在本轮范围）。
- **WidgetKit 刷新节流**：属系统行为，不是 bug；本轮目标是「快照正确 + 可见刷新」，不做实时数据承诺。
- **回退**：移除 `MotoNavWidget` target 与 `WidgetSnapshotStore` 调用即可恢复，主 App 逻辑与 Bundle ID 零变化。

## 附录 A：巨魔 iOS 15/16 Widget 沙盒排查（issue #873）

若 Widget 读不到 App Group 且小组件日志显示容器落到 `PluginKitPlugin/{主App ID}`：
1. 确认 **Widget 扩展的 entitlements 不含任何 unsandbox 私有 entitlement**；
2. 仅给 Widget 扩展的 MachO（不是主 App）用 `ldid` 补签 `com.apple.private.security.container-required = com.u238zyc.hyc.widget`，再由巨魔重装；
3. 重装后在巨魔设置里「Rebuild Icon Cache / Reload App Registrations」。

## 附录 B：2026-12-26/27 真机复盘与最终修复

- **现象**：Widget 扩展被巨魔正常加载（小/中尺寸均显示），但全部停在「尚未收到 App 快照 / 等待快照」，即 `WidgetSnapshot.load()` 返回 nil。
- **根因 1（决定性）**：CI 用 `CODE_SIGNING_ALLOWED=NO` + 删 `_CodeSignature` + `strip -S`，entitlements 从未嵌入 MachO。TrollStore `RootHelper/main.m signApp()` 只 `dumpEntitlementsFromBinaryAtPath` **保留已有** entitlements，不会主动加 `com.apple.security.application-groups`（主程序全空时 fallback 的 `TROLLTROLL.*` 也不含 App Group）。巨魔是 jailed permasigned，未声明 `no-sandbox` 的 App 会被补 `container-required`，因此主 App 仍在沙盒内，无法扫描 `/var/mobile/Containers/Data/`。
- **已尝试并证伪的方案 B**（主 App 直写 Widget 沙盒）：因主 App 有沙盒而失败，代码保留作兼容兜底。
- **最终方案 A**：CI 打包阶段对主 App、Widget MachO 分别 ad-hoc `codesign --force --sign - --entitlements`，写入 `application-identifier = TROLLTROLL.<bundle id>`、`com.apple.developer.team-identifier = TROLLTROLL` 及两组 App Group ID（带/不带 `TROLLTROLL.` 前缀）；巨魔安装时保留这些 entitlements，两端共享容器生效。Swift 侧 `activeGroupID()` 按顺序取首个 `containerURL(forSecurityApplicationGroupIdentifier:) != nil` 的 ID。
- **诊断码**：无快照时小组件底部显示 `等待快照 · Gx My Fz`——`G`=App Group 授权是否生效、`M`=Widget 沙盒 marker 是否写入、`F`=本地快照文件是否存在。下次真机若仍失败，截图中的这三个标志可直接定位断点。
