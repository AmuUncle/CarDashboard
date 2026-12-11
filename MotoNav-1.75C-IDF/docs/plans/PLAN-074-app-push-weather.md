# PLAN-074 · 天气改为 App 侧主动推送 + 锁屏后台可更新

| 项 | 内容 |
|---|---|
| 编号 | PLAN-074 |
| 关联任务 | T-097 |
| 级别 | B（iOS 3 文件 + iOS 工程配置 + 固件 1 文件） |
| 状态 | 已实施待验收（2026-12-11 16:45；用户确认后实施，4 文件；未编译未烧录） |
| 日期 | 2026-12-11 |

## 一、背景与问题

PLAN-072/T-095 给巡航页加了天气卡片，但调研发现天气数据获取完全依赖**固件发 `T,W` 触发 iOS 拉取**：

- `PageNavigation.h:418` 滑到天气页 `page==1` 才发 `T,W`；
- `PageNavigation.h:634` `weatherTick()` 首行 `if (page != 1) return`，只有停在天气页才每 30s 重试、15min 过期重拉。

**后果**：巡航是默认落地页（PLAN-051 连接后自动进巡航），开机直进巡航、从不进天气页 → 固件 `wxHave=false` → 天气卡片永远不显示；且 iOS 天气只存内存不持久化，App 重启后归零。

## 二、用户目标与决策（2026-12-11 16:37）

**目标**：天气任务全部改由 App 侧主动推送——认证后推一次、每 30 分钟推一次、失败 30s 重试，固件不再主导节奏。

| 决策点 | 用户选择 |
|---|---|
| 固件天气页即时请求 `T,W`（slideFinish 那处） | **保留**（用户主动滑到天气页仍即时刷新） |
| 天气数据持久化（UserDefaults） | **不持久化**，App 重启靠认证推送重新拉 |
| 30 分钟定时的驱动方式 | **仅靠定位回调驱动**（照抄遥测双驱动范式，不用裸 Timer） |

## 三、可行性结论（已查证）

### 3.1 锁屏后 App 还能干活——能（有前提）

| 条件 | 现状 | 依据 |
|---|---|---|
| 后台模式 | 已声明 `location` + `bluetooth-central` + `audio` | `Info.plist:46-51` |
| 定位权限 | `NSLocationAlwaysAndWhenInUse` 齐全 | `Info.plist:58-61` |
| 后台定位开关 | 连屏即开：`isReady=true` → `TelemetryReporter.start()` → `setTelemetryActive(true)` → `allowsBackgroundLocationUpdates=true`、`pausesLocationUpdatesAutomatically=false` | `BleLink.swift:44-52`、`TelemetryReporter.swift:53-62`、`SearchService.swift:214-233` |
| 定位回调通道 | `didUpdateLocations` 每帧调用，锁屏仍活跃 | `SearchService.swift:235-244` |

**结论**：只要 BLE 连着圆屏（骑车锁屏放兜里的典型场景），后台定位持续、回调持续 → 天气推送挂回调上能正常跑。

### 3.2 三条驱动路径评估

| 路径 | 锁屏可用 | 结论 |
|---|---|---|
| `Timer` 每 30 分钟 | ❌ 被系统挂起 | 不采用 |
| 认证成功回调 | ✅ 一次性事件 | 采用——认证后推一次 |
| 定位回调 `didUpdateLocations` | ✅ 连屏时常开 | 采用——30min 到期 / 30s 重试都在里面判时间戳 |

### 3.3 硬边界（用户须接受）

1. **App 进程被系统杀掉** → 定位回调不来 → 30min 推送与 30s 重试都停摆。项目未开 `fetch`/静音推送，无法 100% 保证；靠后台定位尽量保活。
2. **定位新鲜度 <120s**（`Weather.swift:45`）——锁屏回调稀疏时个别回调可能被判过期，等下一次回调即可。
3. **App 重启不持久化**——重启后到首次成功推送前，板子天气卡片为空（或无数据），属预期。

## 四、iOS 侧设计

### 4.1 Weather.swift — 新增时间戳 + 驱动入口

现有状态：`lastAt`（上次成功拉取）、`retryAt`（失败后 now+30）、`busy`、`messages`、`cacheLifetime`。**全部复用，不新造重试逻辑**。

新增两个时间戳（ autonomy 锚点）：
```swift
private var lastAutoPushAt = Date.distantPast   // 上次自动推送（成功或失败）的时间
private var autoPushInterval: TimeInterval = 30 * 60
```

新增两个入口（内部最终都走 `request()`，复用其 busy/retryAt/缓存/定位守卫）：

```swift
/// 认证成功后调用：推一次（不受 30min 节流限制）。
func pushOnAuthenticated() {
    guard !host.isEmpty, !key.isEmpty else { return }
    lastAutoPushAt = Date()
    request(force: true)
}

/// 定位回调驱动（仿 TelemetryReporter.handle）：判 30min 到期 / 失败 30s 后重试。
/// 只在 App 侧发请求，固件不再靠 weatherTick 轮询。
func onLocationFix(_ fix: CLLocation) {
    guard !host.isEmpty, !key.isEmpty else { return }
    guard let loc = LocationService.shared.location,
          abs(loc.timestamp.timeIntervalSinceNow) < 120,
          loc.horizontalAccuracy >= 0 else { return }   // 与 request 同一新鲜度门槛
    let now = Date()
    // 失败重试：retryAt 已到 && 现在没有在忙 && 距上次自动推送已过 30s
    let retryDue = now >= retryAt
    let intervalDue = now.timeIntervalSince(lastAutoPushAt) >= autoPushInterval
    guard (retryDue || intervalDue) else { return }
    lastAutoPushAt = now
    request(force: true)   // 到期重拉都 force，跳过 iOS 缓存直接刷新
}
```

要点（**关键：成功后必须归零 retryAt**）：
- `retryAt` 由现有 `fetch()` 失败分支设置（`:73`/`:79`，now+30）。**必须在 `build()` 成功末尾把 `retryAt` 归零（`retryAt = .distantPast`）**——否则成功后 `retryDue = now >= retryAt` 恒为 true，每条定位回调都会触发推送，退化为每秒狂拉。这是本次改造最容易踩的坑。
- `busy` 守卫在 `request()` 内部已有，重复调用安全；但 `busy` 只在拉取期间为 true，拉取完成后失效，所以光靠 busy 挡不住，必须靠 retryAt 归零。
- `pushOnAuthenticated` 与 `onLocationFix` 都幂等；认证推一次后 `lastAutoPushAt=now`，30min 内 `intervalDue` 为 false，定位回调不会重复触发。
- `request()` 现有缓存守卫（`!force && 缓存未过期 → push()` 直接返回）在 force=true 时被跳过，所以定时到期必定真拉网络，符合"更新"语义。

### 4.2 BleLink.swift — 认证成功后推一次

在认证成功分支（`BleLink.swift:783-785`：`if BleAuthenticatedReply.accepts(s), !verified { verified = true; ... }`）末尾加：
```swift
Weather.shared.pushOnAuthenticated()
```
与 `syncPhoneClock(force:true)` / `Settings.shared.pushAll()` 同级，都是认证后的一次性推送。

### 4.3 SearchService.swift — 定位回调挂天气驱动

在 `locationManager(_:didUpdateLocations:)`（`:235-244`）里，紧跟 `TelemetryReporter.shared.handle(l)` 之后加：
```swift
Weather.shared.onLocationFix(l)
```
同一条定位回调同时喂遥测和天气，零新增定位开销。

### 4.4 iOS 工程配置

**无新增文件**（三个改动都落在已存在的 .swift 内）→ **不需要改 pbxproj**。Info.plist 后台模式已齐，无需改动。

## 五、固件侧设计

仅改 `PageNavigation.h`：

| 位置 | 改动 |
|---|---|
| `weatherTick()` `:630-636` | **删掉** 15min/30s 的 `T,W` 轮询（`:634` 那行），保留 `if (wxDirty) drawWeather()`；使天气页打开时不再主动索要，完全靠 App 推。保留 `page != 1` 早退（绘制仍需限定天气页）|
| `slideFinish` `:418` | **保留**——用户主动滑到天气页时 `!wxHave || 数据>15min` 仍发 `T,W` 即时拉取（用户决策）|

固件收到 `#W`/`#WX` 的解析链路（`WeatherPage.h::parseWeather`、`wxHave/wxAt`）**完全不动**。

## 六、改动清单

| 文件 | 改动 |
|---|---|
| `ios/MotoNav/Weather.swift` | 加 `lastAutoPushAt`/`autoPushInterval` 两成员 + `pushOnAuthenticated()`/`onLocationFix(_:)` 两方法；`build()` 成功时归零 `retryAt` |
| `ios/MotoNav/BleLink.swift` | 认证成功分支末尾加一句 `Weather.shared.pushOnAuthenticated()` |
| `ios/MotoNav/SearchService.swift` | 定位回调加一句 `Weather.shared.onLocationFix(l)` |
| `MotoNav-1.75C-IDF/main/app/src/pages/PageNavigation.h` | `weatherTick()` 删 `T,W` 轮询行；保留天气页绘制与 slideFinish 即时请求 |

无新文件、无 pbxproj、无 CMake、无新协议命令。

## 六点五、实施记录与对方案的修正（2026-12-11 16:45）

按用户确认实施，改动落在 §六所列 4 文件，无新文件/pbxproj/CMake/协议。实施中发现 §4.1 原设计的裸 `retryAt` 判断有两处逻辑缺陷，做了最小修正：

1. **成功后狂拉**：方案原文靠"成功后 `retryAt=.distantPast`"清状态，但 `onLocationFix` 的 `retryDue = now >= retryAt` 在 `retryAt=distantPast` 时恒为 true → 每次定位回调都会推。修正为新增 `retryPending` 布尔：`retryDue = retryPending && now >= retryAt`；失败分支（i==0 网络错 / build 抛错）置 `retryPending=true`，`build()` 成功置 false。
2. **认证兜底失效 + 窗口空耗**：方案原文在 `pushOnAuthenticated()` 写 `lastAutoPushAt=now`，但认证时定位常未就绪、`request()` 直接 return，导致接下来 30min 既不重试也不定时推。修正为：认证入口**不写**锚点；`lastAutoPushAt` 只在 `build()` 成功时记录（真正的"成功推送"锚点）；`onLocationFix` 派发端也不写锚点——若 request 因 busy 被挡或拉取失败，不空耗 30min 窗口，继续由下一条定位回调兜底。
3. `onLocationFix` 的新鲜度判断改用回调参数 `fix`（与 `request()` 同一 `<120s && accuracy>=0` 门槛），不依赖 `LocationService.shared.location` 再取一次，逻辑更直接。

重试状态机最终不变量：`retryPending` 仅失败置位、仅 build 成功清零；`lastAutoPushAt` 仅 build 成功更新；`retryAt` 失败=now+30、成功/改配置=distantPast。派发端（两个入口）只读状态、不写锚点。

## 七、静态自检清单（已执行 2026-12-11 16:45）

- [x] iOS 三处改动均为在现有文件内添加，无新文件、无 pbxproj 登记
- [x] `onLocationFix` 的 `retryDue`/`intervalDue` 判断正确：30min 到期或失败 30s 后触发，其余时间不打扰
- [x] `lastAutoPushAt` 仅在 `build()` 成功时更新（修正后），认证/定时派发端不写，避免窗口空耗与成功后重复
- [x] 复用现有 `request()` 的 busy/retryAt/缓存/定位守卫，未新造第二套网络拉取逻辑
- [x] `retryPending` 仅失败置位、成功清零；成功后 `retryDue` 为 false，不会每条定位回调狂拉
- [x] 固件 `weatherTick()` 只删请求行、保留绘制；`slideFinish:418` 的 `T,W` 保留（已 grep 确认）
- [x] 无新协议、无颜色/全局符号回归；四文件括号平衡（`()` 与 `[]` 差值与原文件一致，系注释/字符串所致）、`git diff --check` 干净
- [x] **不编译、不烧录、不 build iOS**（用户铁律；iOS 由用户在 Xcode 验证）

改动量：`Weather.swift` +39/-3、`BleLink.swift` +1、`SearchService.swift` +2、`PageNavigation.h` +2/-3。

## 八、已知边界与限制

1. App 进程被杀 → 推送停摆（见 §3.3），无法 100% 保证锁屏定时。
2. 认证后首次推送依赖定位就绪；定位未就绪时 `request()` 会返回"等待手机定位"，需等下一个定位回调的 `onLocationFix` 触发——30s 重试机制会兜住。
3. 不持久化：App 重启后到首次推送前板子天气为空，属预期。
4. 30min 是"距上次自动推送"的滚动窗口，非整点；到点后由第一条定位回调触发。

## 九、验收清单（用户 Xcode build + 固件 flash 后）

1. **认证即推**：App 连上圆屏认证成功后，即使从未进过天气页、直接进巡航，天气卡片数秒内出现数据。
2. **30min 自动更新**：锁屏放兜里骑行超过 30 分钟，回看巡航天气卡片温度/图标已更新（对比 `wxAt` 或更新时间）。锚点从"上次成功推送"起算，认证失败/未就绪不会空耗窗口。
3. **失败 30s 重试**：断网或 API 失败后恢复网络，30s 内自动重新推送成功（看天气卡片恢复）。成功后 `retryPending` 清零，不再反复拉。
4. **天气页即时性保留**：主动滑到天气页，仍能立刻拉到最新数据（slideFinish 的 `T,W` 生效）。
5. **不重复打扰**：30min 内定位回调持续来，但不会反复拉取/推送（看 Xcode 日志 `正在查天气` 频率）。
6. **App 重启**：重启 App 重连后，靠认证推送重新拉到数据（不持久化，重启瞬间为空属预期）。
