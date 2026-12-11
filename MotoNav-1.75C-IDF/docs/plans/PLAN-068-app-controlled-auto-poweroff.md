# PLAN-068 App 可控自动关机 + 直供电不休眠

- 日期：2026-12-11
- 级别：A（固件 + iOS App + BLE 协议 + NVS 持久化）
- 关联任务：T-091
- 状态：待验收（已按方案实施，未编译未烧录，待用户本地验证）

---

## 1. 目标与背景

现行固件是固定 5 分钟闲置关机：`IdlePowerOff.h` 的 `IDLE_POWER_OFF_MS=300000`，`MotoNav.ino:383/541` 在电池供电、无导航/巡航/配对/通话/触摸时倒计时到点就调用 `idlePowerOffShutdown()`。用户后续要**拆除电池、汽车直供**：车辆通电时希望屏幕设备一直不关机，车辆落锁断电则自然断电，不需要软件再关机。

目标：

1. **蓝牙时钟连接（认证通过，即 `bleConnected && bleAuthed`）期间永远不自动关机**，不管闲置多久。
2. 蓝牙断开后是否关机、多久关机由 **App 设置**，固件 NVS 持久化。
3. **默认永不关机**（包括升级后的旧设备）。
4. 检测到**外接直供电**时，关闭“自动屏幕休眠”；Robot Face 闲时屏保**不受影响**（用户明确只禁休眠）。
5. 保留手动关机：`$OFF` 串口命令、PMIC 断电按键路径不改。

## 2. 现状链路（改动前）

| 位置 | 现状 |
|---|---|
| `IdlePowerOff.h:8` | `IDLE_POWER_OFF_MS=300000`，写死 5 分钟 |
| `IdlePowerOff.h:48-63` | `idlePowerOffDue`：导航/交互时重置 `since`；否则比较 `now-since >= 5min` |
| `MotoNav.ino:347-361` | `conn=bleConnected&&bleAuthed` 只用于 UI 连接态/导航重置；断连不重置关机计时 |
| `MotoNav.ino:378-386` | 计算 `navigating`（含连接判据）、`interacting`、`knownPower`，调用 `idlePowerOffDue` 与 `deviceControls.sleepDue` |
| `MotoNav.ino:535-543` | 真正关机还需 `knownPower && idlePowerSupply.batteryOnly && !gStream.holdsPower(...)`，且 RX 队列为空 |
| `ScreenSaver.h` | 复用 `idlePowerOffTimer.since` 做闲时判断；屏保本身不算人为活动 |
| iOS `ScreenSettings.swift:219` | 文案固定写「电池空闲累计 5 分钟关机」 |
| iOS `Settings.swift:439-445` | `#PS,usb,battery` 只管**屏幕休眠**，与关机是两套计时 |

## 3. 用户已确认的决策

| # | 决策点 | 结论 |
|---|---|---|
| 1 | App 设置形式 | **预设档位**：0=永不 / 5 / 15 / 30 / 60 / 180 分钟 |
| 2 | 外接供电时是否仍允许超时关机 | **保留电池判据**：只有电池供电才可能自动关机；外接供电永不自动关机 |
| 3 | 蓝牙连接时禁止范围 | **仅禁止关机**；屏幕休眠/闲时屏保原有逻辑不因蓝牙连接改变 |
| 4 | 断连后倒计时起点 | **断开瞬间重置计时基准**，保证断连后有完整设置时长 |
| 5 | 外接直供电与屏幕休眠 | **外接供电时不自动休眠**（只要 PMIC 确认非电池供电，与蓝牙是否连接无关） |
| 6 | 外接直供电与屏保 | **只禁休眠，不禁屏保**；Robot Face 闲时屏保照常弹出 |

## 4. 设计方案

### 4.1 数据与状态

新增固件全局（放 `DeviceContext.h`，靠近 `idlePowerOffTimer`）：

```cpp
// 0=永不自动关机；合法值仅 0/300/900/1800/3600/10800 秒
uint32_t autoPowerOffSec = 0;
String pendingAutoPowerAck;
```

NVS（namespace `motonav`）新增 key `autopoweroff`：

- 读取：`pr.getUInt("autopoweroff", 0)`
- 校验：必须是上述 6 个档位之一，否则回落 0
- **不迁移旧值**：key 不存在即 0，升级后默认永不关机
- 写入：仅 BLE `#AUTOFF,n` 成功时写；越界/非法不写

### 4.2 行为矩阵

| BLE 认证连接 | 供电 | 设置值 | 自动关机 | 自动屏幕休眠 |
|---|---|---|---|---|
| 是 | 任意 | 任意 | **永不** | 按原 `#PS` 设置（外接供电见下行） |
| 否 | 外接直供 | 任意 | 永不（电池判据） | **禁止** |
| 否 | 电池 | 0（默认） | 永不 | 按原 `#PS` 设置 |
| 否 | 电池 | N 分钟 | 从最后人为活动/断连时刻计 N 分钟 | 按原 `#PS` 设置 |
| 否 | 供电未知 | 任意 | 永不（沿用现有 `!knownPower` 保护） | 不自动休眠 |

时间线（电池、设置 30 分钟）：

```
t=0        开机 / 最后触摸 / 断连 → idlePowerOffTimer.since = now
t<30min    导航/巡航/配对/通话/触摸 → since 持续重置（现有逻辑）
t=30min    无交互且 RX 队列空 → idlePowerOffShutdown()
```

### 4.3 固关机判定改造

`IdlePowerOff.h`：把 5 分钟常量改为**调用方传入的超时毫秒数**，新增 `limitMs` 参数：

```cpp
static inline bool idlePowerOffDue(IdlePowerOffTimer *timer, uint32_t now,
                                   bool navigating, bool interacting,
                                   uint32_t limitMs) {
  if (!timer->armed || navigating || interacting) {
    idlePowerOffReset(timer, now);
    return false;
  }
  if (!limitMs) return false;   // 0 = 永不关机；不重置 since，保住屏保/休眠语义
  return (uint32_t)(now - timer->since) >= limitMs;
}
```

- 删除 `IDLE_POWER_OFF_MS`（全局零引用，已 grep 确认）
- `idlePowerOffDueOnBattery` 同步加 `limitMs` 形参并透传（保持接口对称）
- 导航/交互时仍重置 `since`，`limitMs=0` 时**不重置**，避免误伤屏幕休眠与屏保的闲时基准

`MotoNav.ino`：

- `conn` 已存在（`:347`），断连分支 `:353-360` 内新增 `idlePowerOffReset(&idlePowerOffTimer, millis())` → 断连后重新计满
- `:383` 与 `:541` 两处调用改为传 `powerOffLimitMs`：
  ```cpp
  const uint32_t powerOffLimitMs =
      (!conn && autoPowerOffSec) ? (uint32_t)autoPowerOffSec * 1000UL : 0;
  ```
  注意 `conn` 与 `powerOffLimitMs` 必须在两处调用前可见；若现有作用域不够，提到 loop 顶部计算。
- `:385-386` 自动休眠条件加外接供电守卫：
  ```cpp
  if (!deviceControls.asleep && knownPower && idlePowerSupply.batteryOnly &&
      deviceControls.sleepDue(...)) controlSleep();
  ```
  只挡**自动休眠**；电源键手动休眠（`powerShortPress`）不受影响。

### 4.4 BLE 协议（新增，兼容旧 App）

| 方向 | 命令/回包 | 含义 |
|---|---|---|
| App → 板 | `#AUTOFF,n` | n ∈ {0,300,900,1800,3600,10800} 秒 |
| 板 → App | `AUTOFF,n` | ACK，回报**当前生效值**；非法值不改状态，仍回当前值 |
| App → 板 | `#AUTOFF?` | 查询，回 `AUTOFF,n` |

- `CommandReceiver.h` 在通用兜底前解析，严格校验（拒绝空串、尾字符、越界；不允许 `toInt()` 把非法输入吞成 0）。
- 写入成功后 `idlePowerOffReset(&idlePowerOffTimer, millis())`：**避免设置 5 分钟后因历史闲置过长而立刻关机**。
- `DeviceContext.h` 加 `pendingAutoPowerAck`，`Notifications.h` 复用现有 ACK 发送链（已认证才发）。
- 旧 App 不认识该命令/ACK，行为不变（仍受固件默认“永不关机”保护）。

### 4.5 iOS App

| 文件 | 改动 |
|---|---|
| `NaviBridge.swift` | 新增 `@Published private(set) var autoPowerOffSec`（UserDefaults key `auto_power_off_sec`，默认 0）；`static let autoPowerOffOptions=[0,300,900,1800,3600,10800]`；`sendAutoPowerOff(_:)`（未连接禁用、档位钳制）、`autoPowerReply(_:)`（ACK 校正+持久化）、`queryAutoPowerOff()` 发 `#AUTOFF?` |
| `MotoNavApp.swift` | `BleLink.shared.onNotify` 里解析 `AUTOFF,n` → `NaviBridge.shared.autoPowerReply(v)` |
| `ScreenSettings.swift` | `ScreenKeysPowerSettings` 的「供电休眠」卡内加 Picker「自动关机」：永不/5分钟/15分钟/30分钟/1小时/3小时；未连接时禁用；`onAppear` + `onChange(verified)` 查询固件权威值；把旧文案「电池空闲累计 5 分钟关机」改为新语义说明 |

App 状态只是本地缓存，**固件 NVS 是权威值**：每次进电源设置页/连接认证后查询对齐；不发乐观更新，等 ACK。

### 4.6 与屏保（T-090）的关系

本方案不改 `ScreenSaver.h`，也不改 `screenSaverStateTick()` 的位置。外接直供电只跳过自动屏幕休眠，**屏保仍按 60~90s 弹出**。PLAN-067 的“屏保退出后立即重触发”修复仍是独立待实施任务，二者互不依赖。

## 5. 改动清单（精确到文件）

| 文件 | 具体改动 |
|---|---|
| `main/app/IdlePowerOff.h` | 删 `IDLE_POWER_OFF_MS`；`idlePowerOffDue` / `idlePowerOffDueOnBattery` 加 `limitMs`，`0=永不` |
| `main/app/src/core/DeviceContext.h` | 加 `autoPowerOffSec`、`pendingAutoPowerAck` |
| `main/app/MotoNav.ino` | setup 读 NVS `autopoweroff` 并校验；loop 算 `powerOffLimitMs`；断连重置计时；两处 `idlePowerOffDue` 传参；自动休眠加 `batteryOnly` 守卫 |
| `main/app/src/protocol/CommandReceiver.h` | `#AUTOFF,n` / `#AUTOFF?` 解析、严格校验、写 NVS、重置计时、ACK |
| `main/app/src/connectivity/Notifications.h` | 发 `pendingAutoPowerAck` |
| `ios/MotoNav/NaviBridge.swift` | 状态/常量/命令/ACK/查询四个接口 |
| `ios/MotoNav/MotoNavApp.swift` | ACK 分发 |
| `ios/MotoNav/ScreenSettings.swift` | Picker + 文案 + 查询时机 |
| `TASKS.md` / 流水日志 / 本 PLAN | 台账与文档 |

## 6. 风险与边界

- **PMIC 判据**：直供电检测依赖 AXP `STATUS1` bit5（VBUS-good）；拔电池后汽车供电接 VBUS 时 `batteryOnly=false`。若 PMIC 读不到，`knownPower=false`，现有逻辑不关机也不自动休眠（保守安全）。
- **`since` 双重用途**：屏保和休眠都读它。`limitMs=0` 时必须只返回 false、不重置 `since`，否则屏保/休眠节奏被破坏。
- **断连重置**：`conn` 从 true→false 时重置；若断连瞬间正在导航，`resetNavState()` 也会重置，二者不冲突。
- **设置生效时机**：设置命令到达时可能已闲置很久，必须重置计时，否则立刻关机。
- **ACK 时机**：`sendPendingAck()` 要求认证通过；App 必须在 `verified` 后再查询。
- **手动关机**：`$OFF` 串口与 PMIC 按键路径不动，“永不关机”不阻止人为关机。
- **旧文档**：历史 LOG/PLAN 里的“5 分钟关机”描述保留为历史记录，不回改；仅改 App 当前可见文案。

## 7. 实施步骤（每步静态自检）

1. 固件：`IdlePowerOff.h` 参数化 → grep 全部调用点确保两处都传参、零残留固定宏。
2. 固件：`DeviceContext.h` + `MotoNav.ino` NVS/loop 接线 → 检查 `conn`/`powerOffLimitMs` 作用域、`batteryOnly` 守卫、断连重置。
3. 固件：`CommandReceiver.h` + `Notifications.h` 协议 → 检查严格解析、档位、NVS 写入、ACK 变量配对。
4. iOS：`NaviBridge.swift` + `MotoNavApp.swift` + `ScreenSettings.swift` → 检查 UserDefaults 默认值、ACK 解析、Swift 6 `self.`、iOS 15 API。
5. 文档：更新 TASKS.md / 流水日志 / MEMORY.md（新契约）。**助手不编译**，由用户本地 `idf.py -p COM3 flash monitor` + Xcode build 验收。

## 8. 验收标准（用户本地）

1. 默认（未下发 `#AUTOFF`）：蓝牙不连、静置超过 5 分钟，**不关机**。
2. App 设为 5 分钟：蓝牙连接状态静置 10 分钟以上，**不关机**；断开手机后重新计满 5 分钟才关机。
3. 设为 5 分钟时若已闲置很久，下发命令后**不会立刻关机**。
4. 设为「永不」后，断连并静置再久也不关机。
5. 汽车直供（拔电池、VBUS 有效）：屏幕**不自动休眠**；Robot Face 闲时屏保仍会弹出；人为操作立即回原界面。
6. 电池供电 + 原 `#PS` 休眠设置：休眠/唤醒行为与改动前一致。
7. 导航/巡航/配对/来电期间不关机；`$OFF` 手动关机仍有效。
8. App 重启/固件重启后：设置值从 NVS/UserDefaults 恢复一致；进电源设置页能读到固件权威值。

## 9. 回滚

- 固件：删 `autoPowerOffSec`/ACK 变量与协议分支，`idlePowerOffDue` 恢复 `IDLE_POWER_OFF_MS`，loop 两处调用恢复原参，去掉 `batteryOnly` 休眠守卫与断连重置。
- NVS 旧 key `autopoweroff` 可保留不读（无副作用）；iOS 删 Picker 与状态字段即可，UserDefaults key 悬空无害。

## 10. 用户确认记录

用户在 2026-12-11 已确认 6 项决策（见 §3），11:25 回复「一起做」确认实施。已按 §5 完成固件 5 文件 + iOS 3 文件改动；静态自检：`IDLE_POWER_OFF_MS` 零残留、两处 `idlePowerOffDue` 均传 5 参、ACK 变量收发配对、严格档位校验、iOS ACK 分发与 UI 查询接线齐全。未编译未烧录，待用户按 §8 验收。
