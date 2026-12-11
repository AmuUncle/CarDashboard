# LOG-2026-12-11 自动关机可控化 + 屏保不返回修复

- 日期：2026-12-11
- 关联任务：T-091（PLAN-068）、T-090（PLAN-067）
- 状态：实施完成，待用户本地烧录/Xcode 验收

---

## 一、背景与需求

用户后续要拆除电池、汽车直供圆屏：车辆通电期间希望设备一直不关机，落锁断电自然断电；同时反馈最新固件里**进入屏保后再也不会自动返回原界面，一直循环播放不同表情**。

两项工作一起推进：

1. 把固定 5 分钟关机改成 App 可控，默认永不关机。
2. 修复屏保退出后立即重触发（用户观察到的“永不返回 + 循环换脸”）。

## 二、关键决策（用户确认）

| 项 | 决策 |
|---|---|
| 档位 | 0=永不 / 5 / 15 / 30 / 60 / 180 分钟，预设档位 |
| 默认值 | 0（永不）；NVS 缺 key 即 0，旧设备升级后不再自动关机 |
| 蓝牙连接 | 认证连接期间永不关机；仅禁止“关机”，不禁止休眠/屏保 |
| 断连计时 | 断连瞬间重置计时基准，保证完整设置时长 |
| 供电判据 | 保留电池判据：外接/车机直供永不软件关机 |
| 外接供电休眠 | 禁止自动屏幕休眠（与蓝牙无关），但 Robot Face 屏保照常 |
| 手动关机 | `$OFF` 串口与 PMIC 按键路径不变 |

## 三、实施内容

### 3.1 T-090 屏保不返回（PLAN-067）

只改 `src/power/ScreenSaver.h` 3 处：

- 新增 `screenSaverLastExitAt`
- 退出分支记 `now`
- 待机判断用 `idleBase = max(screenSaverLastExitAt, idlePowerOffTimer.since)`

**未触碰 `idlePowerOffTimer.since`**，关机语义不变。根因是屏保期间不算人为活动、`since` 不走，退出时 `now-since` 已超过新抽的闲时阈值，下一帧立即再次触发；每次重进都会 `face_init(esp_random())` 重新随机表情，所以表现为不停换脸。

### 3.2 T-091 可控关机（PLAN-068）

固件 5 文件：

| 文件 | 改动 |
|---|---|
| `IdlePowerOff.h` | 删固定 5min 宏；`idlePowerOffDue`/`idlePowerOffDueOnBattery` 加 `limitMs`，0=永不且不重置 `since` |
| `DeviceContext.h` | `autoPowerOffSec`、`AUTO_POWER_OFF_STEPS`+`autoPowerOffValid()`、`pendingAutoPowerAck` |
| `MotoNav.ino` | setup 读 NVS `autopoweroff` 并校验；断连分支重置计时；loop 算 `powerOffLimitMs` 并传两处判定；自动休眠加 `batteryOnly` 守卫 |
| `CommandReceiver.h` | 严格解析 `#AUTOFF,n` / `#AUTOFF?`；写 NVS；改档位重置计时；非法值 ACK 当前值 |
| `Notifications.h` | 发送 `pendingAutoPowerAck` |

iOS 3 文件：

| 文件 | 改动 |
|---|---|
| `NaviBridge.swift` | `autoPowerOffOptions`、`autoPowerOffSec`（UserDefaults 默认 0）、`sendAutoPowerOff`/`autoPowerReply`/`queryAutoPowerOff` |
| `MotoNavApp.swift` | ACK `AUTOFF,n` 分发 |
| `ScreenSettings.swift` | 「供电休眠」卡加 6 档 Picker、更新文案、进页/认证后查询固件权威值 |

协议：`#AUTOFF,n` → `AUTOFF,n`；`#AUTOFF?` → `AUTOFF,n`。固件 NVS 是权威，App 不发乐观更新。

## 四、静态自检

- `IDLE_POWER_OFF_MS` 全局零残留；两处 `idlePowerOffDue` 调用均传 5 个参数
- `limitMs=0` 分支只返回 false，不重置 `since`（屏保/休眠基准不丢）
- `pendingAutoPowerAck` 在 `DeviceContext.h` 定义、`Notifications.h` 收发配对
- `parseAutoPowerOff` 拒空串/非数字/尾字符/越界/非法档位；只接受 6 个预设值
- 固件断连重置放在 `conn` true→false 分支、两处关机判定之前
- 外接供电守卫只加在**自动休眠**，手动电源键休眠不受影响
- iOS 新符号接线齐全；UserDefaults 用 `object(forKey:) == nil` 区分“没存过”和“存了 0”
- 未引入 24 位颜色、局部擦除矩形或新的跨文件函数声明需求
- **助手未编译未烧录**（项目铁律）

## 五、验收要点（用户本地）

1. 默认静置超过 5 分钟不关机（蓝牙不连）
2. App 设 5 分钟：连接期间静置 10 分钟不关机；断连后重新计满 5 分钟才关机
3. 长时间闲置后下发 5 分钟档位，不立刻关机
4. 「永不」档断连静置再久也不关机
5. 拔电池车机直供：屏幕不自动休眠，Robot Face 屏保仍弹出；人为操作立即回原界面
6. 屏保 10~30s 后自动返回原表盘，且原表盘持续可见；再静置 60~90s 才弹下一次
7. 电池供电 + 原 `#PS` 休眠行为不变；导航/巡航/配对/来电不关机；`$OFF` 手动关机有效
8. App/固件重启后设置值从 UserDefaults/NVS 恢复一致

## 六、回滚

- T-090：删 `screenSaverLastExitAt`、退出记 `now`、判断恢复用 `idlePowerOffTimer.since`
- T-091：删 `autoPowerOffSec`/ACK/`#AUTOFF` 分支，恢复固定超时调用与休眠条件；NVS 旧 key 可保留不读，iOS UserDefaults key 悬空无害
