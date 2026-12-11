# PLAN-075 · App 可配置屏保开关与闲时时长

| 项 | 内容 |
|---|---|
| 编号 | PLAN-075 |
| 关联任务 | T-098 |
| 级别 | B（固件多处 + iOS 3 文件） |
| 状态 | 已实施待验收（2026-12-11 16:56；用户确认后实施，8 文件；未编译未烧录未 build iOS） |
| 日期 | 2026-12-11 |

## 一、背景与现状

PLAN-066/T-089 的 Robot Face 闲时屏保当前**没有总开关**——只要满足闲时条件（非巡航/导航/配对/来电、page==0、无触摸）就会触发。`ScreenSaver.h:8-12` 四个参数集中文件顶部，注释已预留"app 可配置"：

```cpp
static uint32_t ssIdleMinMs  = 60000;   // 闲时下限 60s
static uint32_t ssIdleJitter = 30000;   // 抖动 0~30s → 触发点 60~90s
static uint32_t ssShowMinMs  = 10000;   // 显示下限 10s（本次不改）
static uint32_t ssShowJitter = 20000;   // 抖动 0~20s → 显示 10~30s（本次不改）
```

**用户需求（2026-12-11 16:46）**：App 增加屏保开关（默认开启）+ 闲时等待时间可配置。

## 二、用户决策（2026-12-11 16:47）

| 决策点 | 用户选择 |
|---|---|
| "屏保时间"指哪段 | **闲时等待时间**（无操作多久后弹出，原 60~90s）；显示时长保持 10~30s 随机不变 |
| 时间配置形态 | **固定档位下拉**（照抄自动关机，固件只接受预设档位，越界回落默认） |
| iOS 设置项位置 | **独立「屏保」卡片** |

## 三、总体设计

完全照抄 PLAN-068 自动关机的成熟范式：固件 NVS 权威、App 不乐观更新、ACK/查询回包校正本地。链路：`iOS 设置卡片 → BLE #SS 命令 → 固件解析+写 NVS+回 ACK → ScreenSaver 读配置控制触发`。

### 3.1 配置语义

| 配置项 | 值域 | 默认 | 语义 |
|---|---|---|---|
| 开关 | 0/1 | **1（开启）** | 0=完全不触发屏保（即便闲时）；1=按闲时规则触发 |
| 闲时档位（秒） | 见下 | **60** | 基础等待秒数；实际触发 = 档位 + 0~30s 随机抖动（保留现有 jitter 机制） |

**档位表**（秒 → UI 文案）：`30 → 30 秒` / `60 → 1 分钟` / `120 → 2 分钟` / `300 → 5 分钟` / `600 → 10 分钟`。

说明：
- 默认 60s + 0~30s 抖动 = 现有 60~90s 行为，老用户无感知变化。
- 显示时长 `ssShowMinMs/ssShowJitter` 不动（仍 10~30s 随机）。
- 关闭开关时：`screenSaverStateTick` 在待机分支最前面直接 return（不进入屏保）；若关命令到达时屏保正显示，下一次 tick 的 `condBroken` 之外还需立即退出——在 tick 顶加 `if (!ssEnabled && screenSaverOn) { screenSaverOn=false; screenSaverLastExitAt=now; screenSaverRedrawPending=true; }` 保证关掉即恢复表盘。

## 四、固件侧改动

### 4.1 `DeviceContext.h`（配置变量 + 档位校验 + ACK 缓冲）

紧邻 `autoPowerOffSec`（:184）追加：

```cpp
// PLAN-075 屏保配置：固件 NVS 权威，App ACK 校正。
bool ssEnabled = true;                 // 默认开启
uint32_t ssIdleSec = 60;               // 闲时档位秒数，默认 60
static const uint32_t SS_IDLE_STEPS[] = {30, 60, 120, 300, 600};
static inline bool ssIdleValid(uint32_t s) {
  for (unsigned i = 0; i < sizeof(SS_IDLE_STEPS)/sizeof(SS_IDLE_STEPS[0]); i++)
    if (SS_IDLE_STEPS[i] == s) return true;
  return false;
}
```

ACK 缓冲（:56 `pendingAutoPowerAck` 旁）：`String pendingSsAck;`

### 4.2 `MotoNav.ino` 启动读 NVS（:139 自动关机之后）

```cpp
ssEnabled  = pr.getBool("ssenable", true);
const uint32_t savedSsIdle = pr.getUInt("ssidle", 60);
ssIdleSec  = ssIdleValid(savedSsIdle) ? savedSsIdle : 60;
```

### 4.3 `CommandReceiver.h` 解析/下发/查询（照抄 `parseAutoPowerOff` 与 `:158-173`）

- 严格解析 `#SS,<0|1>,<sec>`：`startsWith("#SS,")`，两段逗号分隔，开关必须是 0/1，`sec` 全数字且 `ssIdleValid` 通过；拒绝空串/非数字/尾字符/非法档位。
- 合法且与现值不同时：写 `ssEnabled`/`ssIdleSec`、写 NVS（`ssenable` bool + `ssidle` uint）、`screenSaverKick()`（改配置算作人为操作，立即退出当前屏保并重抽闲时）、LOGI。
- 无论合法与否都回 ACK `SS,<en>,<idle>`（`en`=1/0，`idle` 为当前生效档位）。
- 查询 `#SS?` → 回当前 ACK。

### 4.4 `Notifications.h` ACK 发送（:52 自动关机之后）

```cpp
if (pendingSsAck.length()) {
  txChar->setValue((uint8_t *)pendingSsAck.c_str(), pendingSsAck.length());
  txChar->notify(); pendingSsAck = "";
}
```

### 4.5 `ScreenSaver.h` 读配置（不用再把参数提成全局）

`ssIdleMinMs/ssIdleJitter` 两个 static 改为从配置派生——在每次抽闲时时算：

```cpp
// 替换 :9-10 两个 static 定义为：
static inline uint32_t ssIdleBaseMs() { return ssIdleSec * 1000UL; }
static const uint32_t SS_IDLE_JITTER_MS = 30000;  // 抖动固定 0~30s
```

所有用到 `ssIdleMinMs` 的地方（:45 退出重抽、:54 首轮抽、:58 比较）改为 `ssIdleBaseMs()`；`ssIdleJitter` 改 `SS_IDLE_JITTER_MS`。`ssShowMinMs/ssShowJitter` 不动。

`screenSaverStateTick` 顶部加开关守卫（含"关命令到达时立即退出"）：

```cpp
void screenSaverStateTick(uint32_t now) {
  if (!ssEnabled) {
    if (screenSaverOn) {                      // 关闭时若正显示，立即恢复
      screenSaverOn = false;
      screenSaverLastExitAt = now;
      screenSaverRedrawPending = true;
    }
    return;
  }
  ... // 原有逻辑
}
```

注：`ssEnabled/ssIdleSec/ssIdleValid` 在 `DeviceContext.h`，经 `MotoNav.ino:7` 早于 `ScreenSaver.h:40` include，可见。`screenSaverKick()` 已在 `FunctionDeclarations.h:95` 声明，`CommandReceiver.h` 可见。

## 五、iOS 侧改动

### 5.1 `NaviBridge.swift`（状态 + 协议，照抄 `autoPowerOffSec` 区 :97-102 / :1124-1143）

```swift
static let ssIdleOptions = [30, 60, 120, 300, 600]
@Published private(set) var ssEnabled: Bool = {
    let d = UserDefaults.standard
    return d.object(forKey: "ss_enabled") == nil ? true : d.bool(forKey: "ss_enabled")
}()
@Published private(set) var ssIdleSec: Int = {
    let d = UserDefaults.standard
    return d.object(forKey: "ss_idle_sec") == nil ? 60 : d.integer(forKey: "ss_idle_sec")
}()

/// 下发开关+档位；不发乐观更新，等固件 ACK "SS,en,idle" 校正。
func sendScreenSaver(enabled: Bool, idleSec: Int) {
    guard BleLink.shared.isReady, BleLink.shared.verified,
          Self.ssIdleOptions.contains(idleSec) else { return }
    BleLink.shared.send("#SS,\(enabled ? 1 : 0),\(idleSec)")
}
/// 固件回包：以固件值为准并持久化本地缓存。
func screenSaverReply(_ enabled: Bool, _ idleSec: Int) {
    guard Self.ssIdleOptions.contains(idleSec) else { return }
    ssEnabled = enabled; ssIdleSec = idleSec
    UserDefaults.standard.set(enabled, forKey: "ss_enabled")
    UserDefaults.standard.set(idleSec, forKey: "ss_idle_sec")
}
/// 查询固件当前屏保配置。
func queryScreenSaver() { BleLink.shared.send("#SS?") }
```

### 5.2 `MotoNavApp.swift`（回包分流，照抄 `AUTOFF` :61-64）

```swift
if p.first == "SS", p.count == 3, let en = Int(p[1]), let idle = Int(p[2]), en == 0 || en == 1 {
    NaviBridge.shared.screenSaverReply(en == 1, idle); return
}
```

### 5.3 `ScreenSettings.swift` 独立卡片（放在"供电休眠"卡片之后）

```swift
CardView {
    Text("屏保").foregroundColor(AppTheme.text).bold()
    Toggle("启用屏保", isOn: Binding(
        get: { navi.ssEnabled },
        set: { navi.sendScreenSaver(enabled: $0, idleSec: navi.ssIdleSec) }
    )).foregroundColor(AppTheme.text).tint(AppTheme.accent).disabled(!connected)
    VStack(alignment: .leading, spacing: 6) {
        Text("闲时等待").font(.caption).foregroundColor(AppTheme.sub)
        Picker("闲时等待", selection: Binding(
            get: { navi.ssIdleSec },
            set: { navi.sendScreenSaver(enabled: navi.ssEnabled, idleSec: $0) }
        )) {
            Text("30 秒").tag(30); Text("1 分钟").tag(60); Text("2 分钟").tag(120)
            Text("5 分钟").tag(300); Text("10 分钟").tag(600)
        }.pickerStyle(.menu).disabled(!connected || !navi.ssEnabled)
    }
    Text("无操作且停在表盘页达到设定时长（含 0~30 秒随机抖动）后，显示随机机器人表情屏保；触摸或按键立即退出。导航、巡航、配对、通话时不触发。")
        .font(.caption).foregroundColor(AppTheme.sub)
}
.onAppear { navi.queryScreenSaver() }
.onChange(of: ble.verified) { now in if now { navi.queryScreenSaver() } }
```

## 六、改动清单

| 文件 | 改动 |
|---|---|
| `DeviceContext.h` | +`ssEnabled`/`ssIdleSec`/`SS_IDLE_STEPS`/`ssIdleValid`/`pendingSsAck` |
| `MotoNav.ino` | 启动读 NVS `ssenable`/`ssidle` |
| `CommandReceiver.h` | +`parseScreenSaver` + `#SS,`/`#SS?` 处理 + ACK 置位 |
| `Notifications.h` | +`pendingSsAck` 发送块 |
| `ScreenSaver.h` | 时间参数从配置派生 + 开关守卫（关闭即退出） |
| `NaviBridge.swift` | +状态两成员 + `sendScreenSaver`/`screenSaverReply`/`queryScreenSaver` |
| `MotoNavApp.swift` | +`SS` 回包分流 |
| `ScreenSettings.swift` | +独立「屏保」卡片 |

无新文件、无 pbxproj、无 CMake、无新协议命令（`#SS` 为新增命令但复用现有解析/ACK 框架，不算新框架）、无颜色改动。

## 六点五、实施记录与对方案的补充（2026-12-11 16:56）

按用户确认实施，8 文件均按 §四/§五落地，无新文件/pbxproj/CMake/颜色改动。实施中补了方案 §4.5 未明确的一点：

- **改档位立即生效**：`screenSaverKick()` 原本只重置活动信号+退出屏保，保留 `screenSaverNextIdleMs` 旧值——改档位（如 600s→30s）后当前轮仍走旧阈值，要等旧时长耗完才用新档位。已在 kick 里加 `screenSaverNextIdleMs = 0` 强制下一帧用新档位重抽。对原有"改表盘"调用也是良性的（重抽闲时）。关闭开关命令也走 kick，但 tick 顶部 `!ssEnabled` 守卫直接 return、不重抽；下次开启时 nextIdle=0 自然用新档位抽。

## 七、静态自检清单（已执行 2026-12-11 16:56）

- [x] `ssEnabled/ssIdleSec/ssIdleValid` 在 `DeviceContext.h`（:192 区），include 顺序早于 `CommandReceiver.h` 与 `ScreenSaver.h`（均在 MotoNav.ino:7 之后），可见
- [x] `#SS,` 解析严格：拒空/非数字/尾字符/非法档位（`parseScreenSaver`）；非法值不改状态但回当前 ACK
- [x] ACK 三处齐全（DeviceContext:58 定义、CommandReceiver:196-210 置位、Notifications:56 发送），全链路 grep 串通
- [x] NVS 读写：`ssenable` bool + `ssidle` uint，默认 true/60，越界回落 60
- [x] 改配置时 `screenSaverKick()` 立即退出并重抽闲时（含清 nextIdle）；关闭开关时 tick 顶部守卫立即恢复表盘
- [x] `ssIdleBaseMs()` 用于两处赋值（:56 重抽 / :65 首轮）；`ssShowMinMs/ssShowJitter` 未动；旧名 `ssIdleMinMs/ssIdleJitter` 无残留
- [x] iOS 三方法齐全、回包分流正确（`MotoNavApp:65`）、独立卡片 Toggle+Picker 都下发完整状态、不做乐观更新
- [x] 颜色合规、无局部擦除；8 文件括号平衡（DeviceContext 的 `()` 33/34 差与 HEAD 28/29 一致，系注释）、`git diff --check` 干净、无残留标记
- [x] **不编译、不烧录、不 build iOS**（用户铁律）

改动量：固件 5 文件（DeviceContext +11、MotoNav.ino +4、CommandReceiver +38、Notifications +4、ScreenSaver +18/-6）+ iOS 3 文件（NaviBridge +33、MotoNavApp +4、ScreenSettings +21），共 +133/-6。

## 八、验收清单（用户 Xcode build + 固件 flash 后）

1. **默认行为**：不配置时屏保仍在约 60~90s 后触发（与改动前一致）。
2. **开关关闭**：下拉关"启用屏保"后，长时间停留表盘页不再弹屏保；若正在显示则立即恢复表盘。
3. **档位生效**：设 30s 后约 30~60s 触发；设 5 分钟后约 5~5.5 分钟触发（抖动 0~30s）。
4. **掉电记忆**：改配置后重启固件/重连 App，开关与档位保持（NVS + UserDefaults）。
5. **跨手机一致**：固件 NVS 权威，换手机连接后设置页显示固件当前值。
6. **不误触发**：导航/巡航/配对/来电时，即便到达闲时也不弹屏保。
7. **ACK 校正**：下发后 App 显示以固件 ACK 为准，不发乐观更新。
