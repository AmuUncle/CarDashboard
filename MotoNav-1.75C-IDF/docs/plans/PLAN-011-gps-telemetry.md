# PLAN-011：App 定时推送 GPS 速度与位置（遥测链路）

| 项 | 值 |
|---|---|
| 任务编号 | T-009（待建台账） |
| 级别 | A（跨 iOS + 固件，新增协议命令） |
| 状态 | 方案确认（12-02 15:5x 用户选定三项参数） |
| 关联 | 依赖已有 `#v` 速度链路；与 `#GM` 心跳上报同构 |

## 一、目标

手机连上圆屏（BLE 已认证）后，App **持续**（不限导航期）按固定节奏把 GPS 速度推给板子，
同时把 WGS84 经纬度也送过去（板子暂只存内存，为后续找车/方向/日出日落预留）。
速度要求在板子上"跟手但不抖"：只有明显变化才发，且必须有心跳兜底，否则表盘会掉成 NO SPEED。

## 二、现状核查（决定方案形态）

### 2.1 已有的（可直接复用，不重复造）

| 环节 | 位置 | 说明 |
|---|---|---|
| iOS 定位 | `SearchService.swift:168` `LocationService` | `CLLocationManager`，`MotoNavApp.swift:51` App 启动即 `start()`，`@Published location` 持续更新，含 `speed`/`course`/`horizontalAccuracy`/`timestamp` |
| iOS 1Hz 上行范式 | `GMotionReporter.swift` | `Timer(timeInterval:1)` + `RunLoop.main.add(.common)`，`#GM,<0|1|2>` 运动状态上报，含 capability 门控与连接 Epoch 重置 —— 本方案完全照此结构 |
| iOS 发送队列 | `BleLink.swift:346 send()` | 同 key 只留最新、`C` 清屏时按 navigation 白名单清队列、重连补发 `lastState` |
| 固件速度入口 | `CommandReceiver.h:139` | `if (m.startsWith("#v,")) { speedKmh = ...; speedAt = millis(); navDirty = true; }` |
| 固件速度消费方 | `DialSpeed.h`、`MapHud.h`、`NavigationMarkers.h`、`StatusWidgets.h` | 全部读 `speedKmh` + `speedAt`（5s 超时） |
| 固件断开清理 | `MotoNav.ino:273` → `resetNavState()` | 断开时已清 `speedKmh = -1; speedAt = 0` |

### 2.2 缺的

- **非导航期没有速度上报**：`#v` 只在 `NaviBridge`（巡航 `onCruiseLocation`、导航 `mnLocation`）、`RideBridge`、`WebMotor` 里发。
  App 只是连着、没开导航 → 板子 `speedKmh` 永远是 -1。
- **固件没有任何 WGS84 位置字段**：`#p` 是导航局部坐标（x/y 分米 + 朝向），`GInstrumentRuntime` 的 `lat/longitudinal` 是**加速度**（g-sensor 仪表帧），都不是经纬度。

### 2.3 顺带修掉的现存 bug

`NaviBridge.swift:978` / `:1209` 与 `RideBridge.swift:602` 均为：

```swift
let msg = "#v,\(kmh)"
if msg != lastSpeedMsg { lastSpeedMsg = msg; BleLink.shared.send(msg) }
```

**纯变化触发，没有心跳**。而 `DialSpeed.h:8` 判 `millis() - speedAt < 5000`。
后果：匀速巡航或停车等灯超过 5 秒 → 表盘掉成 `NO SPEED`。
→ 本方案的 3s 心跳同时把这个洞补上（导航期由 telemetry 接管心跳，或导航侧也加心跳）。

## 三、协议设计

**拆成两条命令，速度与位置解耦**——导航期的速度归导航、位置归遥测，互不打架。

### 3.1 `#v,<kmh>`（已有，不改格式）

| 字段 | 类型 | 范围 | 说明 |
|---|---|---|---|
| kmh | int | -1 / 0~655 | -1 = 无有效速度（板子显示 NO SPEED） |

固件行为不变：`speedKmh = kmh; speedAt = millis()`。
**新增约定**：`kmh = -1` 时同时把 `speedAt = 0`（现在是无条件写 `speedAt = millis()`，会让 -1 也"看起来新鲜"）。

### 3.2 `#GPS,<lat>,<lon>,<course>,<acc>`（新增）

| 字段 | 类型 | 范围 | 说明 |
|---|---|---|---|
| lat | int32 定点 ×1e6 | -90000000 ~ 90000000 | WGS84 纬度，`39688705` = 39.688705°N |
| lon | int32 定点 ×1e6 | -180000000 ~ 180000000 | WGS84 经度 |
| course | int | -1 / 0~359 | 航向角，-1 = 未知（静止时 iOS 给 -1） |
| acc | int | -1 / 0~999 | 水平精度（米） |

- 典型长度：`#GPS,39688705,116420123,135,8` = 30 字节
- 用 WGS84 原值而非 GCJ-02：板子只存不用，保持唯一真相源；将来要显示在地图上时在需要处转换（iOS 侧已有 `MapGeo.wgsToGcj`）。
- 为什么不把速度塞进 `#GPS`：导航期导航速度与 GPS 速度会有 ±2km/h 差异，同一条命令里写速度会造成两者互相覆盖、数字跳动。拆开后职责清晰。

### 3.3 固件解析（`CommandReceiver.h` `handleText`）

```cpp
if (m.startsWith("#GPS,")) {
  long lat = 0, lon = 0; int course = -1, acc = -1;
  if (sscanf(m.c_str(), "#GPS,%ld,%ld,%d,%d", &lat, &lon, &course, &acc) == 4
      && lat >= -90000000 && lat <= 90000000
      && lon >= -180000000 && lon <= 180000000) {
    gpsLat = lat / 1000000.0f; gpsLon = lon / 1000000.0f;
    gpsCourse = (int16_t)constrain(course, -1, 359);
    gpsAcc = (int16_t)constrain(acc, -1, 999);
    gpsAt = millis(); gpsValid = (lat != 0 || lon != 0);
  }
  return;
}
```

- 固件里 `long` 为 32 位（ESP32），`%ld` 安全；`sscanf` 全项目已在用（`#p`/`#Z`/`#TL`），无新依赖。
- 参数不足 4 个 / 越界 → 整条丢弃（不半更新）。
- **不写 `navDirty`**：首页与表盘每帧重绘，无需触发；导航页也不显示经纬度。

## 四、iOS 侧设计

### 4.1 新增 `TelemetryReporter.swift`

结构对齐 `GMotionReporter`（已验证的 1Hz 上行范式）：

```swift
final class TelemetryReporter {
    static let shared = TelemetryReporter()
    private var timer: Timer?
    private var lastKmh = Int.min, lastSpeedAt = 0.0      // 上次发速度的时刻
    private var lastPos: CLLocationCoordinate2D?, lastPosAt = 0.0
    private var lastInvalidAt = 0.0
    var navigating: () -> Bool = { false }                // 由 BleLink 注入，避免循环引用
}
```

**tick（1Hz，`RunLoop.main` `.common`）流程：**

```
guard BleLink.shared.isReady else { return }

fix = LocationService.shared.location
有效 = fix 存在
    && fix.horizontalAccuracy >= 0 && fix.horizontalAccuracy <= 50
    && |now - fix.timestamp| <= 5s

若 无效：
    每 10s 发一次 "#v,-1" 与 "#GPS,0,0,-1,-1"（让板子明确回 NO SPEED，而不是靠 5s 超时硬掉）
    return

kmh = max(0, Int((fix.speed * 3.6).rounded()))          // speed<0（刚定位）按 0 处理
course = fix.course >= 0 ? Int(fix.course.rounded()) : -1
acc = Int(fix.horizontalAccuracy.rounded())

// 位置：移动 ≥ 5m 或 距上次 ≥ 3s
moved = lastPos == nil || 距离(lastPos, fix.coordinate) >= 5
if moved || now - lastPosAt >= 3:
    send("#GPS,\(lat1e6),\(lon1e6),\(course),\(acc)")

// 速度：非导航期才发（导航期由 NaviBridge/RideBridge 负责）
if !navigating():
    if abs(kmh - lastKmh) >= 1 || now - lastSpeedAt >= 3:
        send("#v,\(kmh)")
```

### 4.2 三个硬参数（用户 12-02 确认）

| 参数 | 值 | 理由 |
|---|---|---|
| 采样/发送基准 | **1Hz** | iOS 定位回调本身多在 1Hz，2Hz 无实效收益、只是翻倍写 BLE |
| 速度变化阈值 | **≥ 1 km/h** | 显示整数 km/h，1 就是最小可见变化；GPS 速度抖动通常 <0.5km/h，天然被滤掉 |
| 心跳 | **3s** | 必须 < `DialSpeed` 的 5s 超时线，留 2s 余量给 BLE 队列抖动 |
| 位置变化阈值 | **≥ 5m** | 1Hz 下 5m 对应 18km/h 以上才每帧触发；低速时自动降为 3s 心跳 |
| 无效定位重发 | **10s** | 避免失锁时刷屏，又能让板子及时进入 NO SPEED |

### 4.3 导航期挂起策略

> **实施调整**：导航期不再"完全不发速度"，改为用导航侧同源速度（`uiSpeed`/`speed`）补 3s 心跳。
> 原因见文末"实施记录"§10.1 —— 挂起会让导航侧"只在变化时发"的老毛病原样保留。


```
navigating = NaviBridge.shared.navigating || NaviBridge.shared.cruising
          || RideBridge.shared.navigating || WebMotor.shared.running
```

- **导航期：不发 `#v`**（速度归导航，避免两条源交替覆盖导致数字跳变）
- **导航期照发 `#GPS`**（位置无竞争方，GPS 持续有值）
- 导航结束 3s 后自动恢复发速度（阈值判断天然生效）

### 4.4 生命周期

| 事件 | 动作 |
|---|---|
| `BleLink.isReady` 变 true | `TelemetryReporter.shared.start()` |
| `isReady` 变 false | `stop()` + 清空 `lastKmh/lastPos`（重连后必须重发，不复用旧防抖状态） |
| App 进后台 | 不特殊处理——`LocationService` 在巡航模式下已 `allowsBackgroundLocationUpdates`；非导航期 App 退后台后 Timer 被系统挂起，属预期（前台才需要表盘速度） |

### 4.5 `BleLink.swift` 改动（3 处小改）

1. `isReady` 的 `didSet` 里启停 telemetry（现在已有 `resetGMotion()` 的位置）。
2. `oneShot` 列表加 `"#v"`, `"#GPS"`：
   ```swift
   let oneShot = ["#GM", "#v", "#GPS", "#TM", ...]
   ```
   → 速度/位置是瞬态量，**不应**进 `lastState` 参与重连补发（补发旧速度会让表盘闪一下过期数字）。顺带把导航侧 `#v` 的这个隐患一起修掉。
3. `C` 清屏的 `navigation` 集合加 `"#GPS"`（`#v` 已在集合内）。

### 4.6 Xcode 工程登记

`MotoNav.xcodeproj/project.pbxproj` 为**逐文件列举**（无 `PBXFileSystemSynchronizedRootGroup`），
新增 `TelemetryReporter.swift` 需照 `GMotionReporter.swift`（`D110A72DC8774B38B3A61D10/11`）补 4 处：

1. `PBXBuildFile` 段
2. `PBXFileReference` 段
3. `MotoNav` group 的 `children`
4. `Sources` build phase

**降级方案**：若 pbxproj 手改后工程打不开，把 `TelemetryReporter` 类整体挪进 `BleLink.swift` 末尾（同 target，无工程改动，代价是文件变长）。

## 五、固件侧设计

### 5.1 `DeviceContext.h` 新增全局（紧跟 `speedKmh` 之后）

```cpp
// ===== GPS 遥测（App 经 BLE 推送，WGS84）=====
float gpsLat = 0, gpsLon = 0;      // 十进制度
int16_t gpsCourse = -1;            // 0~359，-1 未知
int16_t gpsAcc = -1;               // 水平精度（米）
uint32_t gpsAt = 0;                // 最后收到时刻
bool gpsValid = false;             // 本次连接内是否收到过有效定位
```

### 5.2 `CommandReceiver.h`

- `handleText` 加 `#GPS,` 分支（见 §3.3）
- `#v,` 分支补一行：`if (speedKmh < 0) speedAt = 0; else speedAt = millis();`
- `resetNavState()` 末尾加：
  ```cpp
  gpsValid = false; gpsAt = 0; gpsCourse = -1; gpsAcc = -1;
  ```
  断开连接走 `MotoNav.ino:273`，自动覆盖；`C` 清屏也会清。

### 5.3 表盘速度窗（`DialPocket.h` + 三款 Style）

`Style` 加两个字段（放最后，避免打乱现有初始化顺序）：

```cpp
int speedY;      // 速度数字中心 y；0 = 本款不显示速度
int speedSize;   // 数字字号（1 = 6x8 像素/字符）
```

绘制位置：**主数字之后、时分针之前**（速度在盘面上，被针扫过属正常层次；若画在针后会压住指针尾部显得脏）。

```cpp
if (s.speedY && speedKmh >= 0 && (uint32_t)(millis() - speedAt) < 5000) {
  char b[6]; snprintf(b, sizeof(b), "%d", speedKmh);
  const int n = (int)strlen(b);
  const int numW = n * 6 * s.speedSize, unitW = 24;         // "km/h" 字号 1
  const int total = numW + 4 + unitW;
  const float x = CX - total * .5f;
  label(b, x + numW * .5f, (float)s.speedY, s.speedSize, s.accent);
  label("km/h", x + numW + 4 + unitW * .5f, (float)s.speedY + 2, 1, s.ink);
}
```

三款取值（避开副秒盘与 6 点数字，均已按 466 圆屏边界核对）：

| 款 | `speedY` | `speedSize` | 说明 |
|---|---|---|---|
| 4 罗马 | 398 | 2 | 副秒盘（中心 321、半径 46）下沿 367 之下，y=398 处屏幕半宽约 164px，3 位数 + 单位约 60px，安全 |
| 5 阿拉伯 | 330 | 3 | 6 点数字中心 y=392，上留 62px；中央秒针会扫过，属预期 |
| 6 黑盘 | 330 | 3 | 6 点数字中心 y=374，上留 44px；外圈分钟数字内沿 y≈376，不接触 |

款 3 `DialSpeed` **零改动**（本来就显示速度，这次只是让它终于有数据）。

## 六、改动文件清单

### 固件（4 个文件）
| 文件 | 改动 |
|---|---|
| `src/core/DeviceContext.h` | 新增 6 个 GPS 全局变量（§5.1） |
| `src/protocol/CommandReceiver.h` | `#GPS,` 解析分支；`#v,` 的 -1 语义修正；`resetNavState` 清 GPS（§5.2） |
| `src/pages/dials/DialPocket.h` | `Style` 加 `speedY/speedSize`；draw 加分速度窗（§5.3） |
| `DialRoman.h` / `DialArabic.h` / `DialBlack.h` | Style 初始化尾部补 `speedY, speedSize` |

`FunctionDeclarations.h`：本次不新增函数（解析内联在 `handleText`），无需改。

### iOS（3 个文件 + 工程）
| 文件 | 改动 |
|---|---|
| `MotoNav/TelemetryReporter.swift` | **新增**，约 120 行（§4.1） |
| `MotoNav/BleLink.swift` | isReady 启停 + `oneShot` 加 `#v`/`#GPS` + `C` 清屏集合加 `#GPS`（§4.5） |
| `MotoNav.xcodeproj/project.pbxproj` | 登记新文件 4 处（§4.6） |

## 七、风险与自检

| 风险 | 处理 |
|---|---|
| **表盘数字抖动**：GPS 速度在 1Hz 下 ±1km/h 波动，1km/h 阈值会让某些数字反复跳 | 1km/h 已是显示最小粒度；若实测仍跳，把阈值提到 2km/h（一行常量） |
| **蓝牙带宽**：1Hz × 2 条命令 ≈ 60 B/s | 相比地图块（数百 KB/s）可忽略；`BleLink` 队列同 key 合并，积压时只发最新，不会堆 |
| **`#v,-1` 误伤**：导航中 telemetry 不发速度，但若 App 切后台 Timer 挂起，板子会在 5s 后超时 | 超时本身是正确行为（数据不新鲜就不显示） |
| **i(N) 老固件兼容**：旧固件不认识 `#GPS` | `handleText` 无匹配分支则静默忽略，不报错、不断连；`#v` 本来就是老命令，速度照样能用 |
| **pbxproj 手改风险** | 见 §4.6 降级方案 |
| **每帧堆分配** | 速度窗用 `snprintf` + 栈缓冲 + `label()`（直走 `gfx->print(const char*)`），无 `String` |
| **RGB565** | 速度窗复用 Style 里的 `accent`/`ink`，不引入新颜色常量 |
| **局部擦除** | 速度窗跟随每帧全清重绘，无"先擦后画" |

## 八、验收标准

1. 编译通过（固件 `idf.py -p COM3 flash monitor`；iOS Xcode 构建无警告新增）。
2. **非导航期**：开 App 连上圆屏 → 款 3 DialSpeed 立刻显示当前车速（不是 NO SPEED），静止显示 `0`。
3. **跟手性**：开车加减速，表盘数字随之变化，肉眼无明显滞后（≤1.5s）。
4. **不抖**：停车怠速 / 匀速巡航时数字稳定，不来回跳。
5. **心跳兜底**：匀速 60km/h 跑 30 秒，表盘全程有速度，**不出现 NO SPEED**（这条同时验证 §2.3 的 bug 已修）。
6. **三款怀表盘**：罗马/阿拉伯/黑盘底部速度窗正常显示、不被数字或副秒盘遮挡、不越出圆屏。
7. **导航期**：开导航后板子速度由导航驱动，数字不出现两源交替跳变。
8. **失锁**：关闭手机定位权限 → 10s 内板子速度回 NO SPEED。
9. **断连清理**：断开蓝牙后 `speedKmh` 清 -1，GPS 标记失效；重连后瞬间恢复推送。
10. **日志**：`$LOG,3` 下能看到 `#GPS` 收包（可选，用 `LOGD`）。

## 九、不做什么（边界）

- 不改 `#v` 协议格式（老 App / 老固件仍互通）。
- 不在板子上显示经纬度、不做找车/方向/日出日落（本次只存内存，接口预留）。
- 不动 `#p`（导航局部坐标）与 `GInstrumentRuntime`（加速度帧）。
- 不给经典款(0)、1/2 款加速度窗（用户本次只选 4/5/6）。
- 不做 Android 端（本仓库只有 iOS）。
- 不改 BLE MTU / 连接参数。

---

## 十、实施记录（12-02，待验收）

### 10.1 与草案的三处偏差（都是实施中发现草案有洞）

**① 导航期"挂起速度"→ 改为"同源心跳补发"**

草案写的是导航期 telemetry 完全不发 `#v`，让导航侧负责。但导航侧本来就是
`if msg != lastSpeedMsg { send }`（只在变化时发），挂起后 §2.3 那个"匀速 5s 掉 NO SPEED"
的 bug 会原样保留——正是本次要修的。

改为：导航期 telemetry 读导航侧的 `uiSpeed`（NaviBridge/RideBridge）或 `speed`（WebMotorSession），
每 3s 补发一次**同一个值**。值同源 → 不会出现两套数字交替；心跳照旧兜底。

```swift
private var navigationKmh: Int? {
    if NaviBridge.shared.navigating || NaviBridge.shared.cruising { return NaviBridge.shared.uiSpeed }
    if RideBridge.shared.navigating { return RideBridge.shared.uiSpeed }
    if WebMotorSession.shared.running { return WebMotorSession.shared.speed }
    return nil
}
```
顺带：`sendInvalid()` 在导航期只发位置无效包，不再发 `#v,-1`——GPS 抖一下不该把导航速度打成 NO SPEED。

**② `LocationService` 必须加"遥测精度"档（草案漏了）**

`LocationService` 默认 `kCLLocationAccuracyHundredMeters`（省电，非导航期用蜂窝/WiFi 定位）。
这个精度下 `CLLocation.speed` 基本不可用，方案里的 50m 精度门槛会永远判无效 → 表盘一直 NO SPEED。

改造（`SearchService.swift`）：两路需求取最高精度，互不覆盖。

| 状态 | desiredAccuracy | activityType | pauses | 后台 |
|---|---|---|---|---|
| 导航/巡航 `preciseActive` | BestForNavigation | .fitness / .automotiveNavigation | false | true |
| 遥测 `telemetryActive` | **Best** | .automotiveNavigation | false | false |
| 都没有 | HundredMeters | .other | true | false |

`setPrecise(on)` 与新增的 `setTelemetryActive(on)` 都只改标志位，精度统一由 `applyLocationPolicy()` 算。
这样导航结束 `setPrecise(false)` 不会把遥测需要的精度一起降掉。

**③ 首帧延到下一轮 runloop（`onLinkReady` 的坑）**

`BleLink.onLinkReady()` 是 `isReady = true` 紧接着 `queue.removeAll()`（补发状态前先清空）。
`start()` 里同步发的第一帧会被这个 `removeAll` 清掉。改为 `DispatchQueue.main.async { tick() }`。

### 10.2 实际改动清单

**固件**

| 文件 | 改动 |
|---|---|
| `src/core/DeviceContext.h` | 新增 `gpsLat/gpsLon/gpsCourse/gpsAcc/gpsAt/gpsValid`（speedKmh 之后） |
| `src/protocol/CommandReceiver.h` | `#GPS,` 解析（sscanf + 越界整条丢弃）；`#v,` 加 constrain(-1,999) 且 `-1` 时清 speedAt；`resetNavState` 清 GPS 标记 |
| `src/pages/dials/DialPocket.h` | `Style` 尾加 `speedY/speedSize`；`draw()` 在主数字后、时分针前画速度窗（数字 + km/h，栈缓冲无 String） |
| `DialRoman.h` / `DialArabic.h` / `DialBlack.h` | Style 尾补 `398,2` / `330,3` / `330,3` |

**iOS**

| 文件 | 改动 |
|---|---|
| `MotoNav/TelemetryReporter.swift` | **新增** 133 行 |
| `MotoNav/SearchService.swift` | `LocationService` 加 `preciseActive/telemetryActive` + `applyLocationPolicy()` + `setTelemetryActive()`；`setPrecise` 改为改标志位 |
| `MotoNav/BleLink.swift` | `isReady.didSet` 启停遥测；`oneShot` 加 `#v`/`#GPS`；`C` 清屏集合加 `#GPS`；`resetGMotion` 连队列/补发表一起清瞬态观测 |
| `MotoNav.xcodeproj/project.pbxproj` | 登记新文件 4 处（ID `D110A72DC8774B38B3A61D20/21`） |

**CI**：`.github/workflows/ios-build.yml` 用 `xcodebuild -workspace` 构建，不含文件清单，
新文件由 pbxproj 驱动 → **无需修改**（已核对）。

### 10.3 静态自检

- RGB565：速度窗复用 `Style.accent` / `Style.ink`，未引入新颜色 ✓
- 前向声明：未新增函数（解析内联在 `handleText`）✓
- 禁局部擦除：速度窗跟随每帧全清重绘 ✓
- 每帧堆分配：`snprintf` + 栈 `char[6]` + `label()` 直走 `gfx->print(const char*)` ✓
- 校时链路契约：未触碰 `sendPendingAck` / `pumpRx` / 配对页 ✓
- 老固件兼容：`handleText` 无匹配分支即静默丢弃 `#GPS`，不断连 ✓
- Swift 5.0，无 strict concurrency 风险 ✓
- 定位权限描述已存在（`Info.plist` NSLocationWhenInUseUsageDescription）✓

---

## 十一、锁屏推送（16:0x 用户追问后的改造）

### 11.1 为什么巡航锁屏能推、遥测不能

| | 巡航 / 导航 | 初版遥测 |
|---|---|---|
| 驱动源 | `CLLocationManager` **定位回调** `didUpdateLocations` → `onCruiseLocation` 里发 `#v` | `Timer` 1Hz |
| 后台定位 | `setPrecise(true)` 设 `allowsBackgroundLocationUpdates = true` | 没开 |
| 锁屏表现 | 定位回调继续投递 → 照常发 | App 进后台 → `Timer` 被系统挂起 → 停发 |

结论：**不是 BLE 不能后台写，是驱动力选错了**。App 已声明 `UIBackgroundModes = location + bluetooth-central + audio`，
后台 BLE 写本来就可用（巡航已经验证过）。

### 11.2 改造（双驱动）

| 路径 | 触发 | 作用 |
|---|---|---|
| `handle(fix)` | `LocationService.didUpdateLocations` | **后台/锁屏主路径**。`force = (applicationState != .active)`，后台跳过阈值直接发（后台定位频率本来就低，全发不浪费） |
| `tick()` | 前台 1Hz `Timer` | 覆盖"静止没有新 fix"的时段（停车等灯），否则板子 5s 后掉 NO SPEED |

配套：

- `applyLocationPolicy()`：`allowsBackgroundLocationUpdates = preciseActive || telemetryActive`
  （原来只有导航开；遥测也开——锁屏放兜里才有人看表盘）。
- 回调里 `handle(l)` 放在 `onCruiseLocation(l)` **之后**：先让 `uiSpeed` 更新，遥测再取同源值，避免发上一帧旧速度。

### 11.3 代价与边界

- **耗电**：非导航期也会持续 GPS（Best 精度）+ 后台常驻。车机场景一般插着电，可接受；
  断开圆屏后 `stop()` 会立刻降回百米精度并关后台定位，不连接时不费电。
- **后台定位频率**：iOS 在静止时会降低投递频率（可能数十秒一次）。后台没有 Timer 心跳，
  超过固件 5s 超时后表盘会显示 NO SPEED，车一动立刻恢复。
  停车等灯时若要求"恒显 0"而不是 NO SPEED，得改固件超时语义（保持最后值），属另一件事，本次不做。
- 若后续想要"省电优先"，加一个设置项切 `telemetryActive` 是否开后台即可（一行判断）。

---

## 十二、验收结论（12-02 16:25）

用户真机烧录 + 真机定位验收：**上述功能全部验收通过**，T-009 关闭。

覆盖范围：四款表盘速度窗显示（款3/4/5/6）、匀速与停车不掉 NO SPEED（心跳生效，导航侧老 bug 一并修复）、失锁回落、导航期同源速度不跳变、锁屏后台推送、回归项（配对/校时/导航/其余表盘）均正常。

已知边界（记录在案，未处理）：后台静止时 iOS 降频投递，超过固件 5s 超时会显示 NO SPEED，车动即恢复；「停车恒显最后值」需改固件超时语义，如需要另开任务。`#GPS` 位置解析已落地但板子无显示消费，验证依赖 `$LOG,3`（受 T-007 串口输入未通影响未现场确认），后续做找车/方向功能时自然覆盖。
