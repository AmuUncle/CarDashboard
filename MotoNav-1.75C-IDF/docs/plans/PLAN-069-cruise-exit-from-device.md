# PLAN-069 板端主动退出巡航（长按 3s + 圆环进度 + 同步 App）

- 日期：2026-12-11
- 级别：B（固件交互 + BLE 通知 + iOS App 状态同步）
- 关联任务：T-092
- 状态：方案待用户确认（尚未实施，助手不编译）

---

## 1. 目标与背景

现行固件的巡航是**双份状态**：板子持有 `cruiseOn` / `inNav`，手机 App 持有 `NaviBridge.cruising`。目前**只有 App 能退出**：App `stopCruise()` → `endCruiseQuietly()` 发 `#z,0` + `resetState()` + 发 `C`；板子收到 `C` → `resetNavState()` 清 `inNav/cruiseOn` + `drawWaiting(WAIT_READY)` 回首页表盘。

用户在开发板上进入巡航后**无法从板端退出**：BOOT 键与触摸都没有接到"退出巡航"这个动作上。目标是在板子上提供**主动退出巡航**入口，并让手机 App 同步结束本次巡航会话，避免两端状态打架。

## 2. 现状链路（改动前）

| 位置 | 现状 |
|---|---|
| `CommandReceiver.h:473-479` | `#z,1` 进入巡航：`cruiseOn=true; inNav=true; navDir="S"` 等；`#z,0` **只清 `cruiseOn`，不清 `inNav`、不回首页** |
| `CommandReceiver.h:227` | `C` 命令 → `stopArriveFx(); progReset(); resetNavState(); drawWaiting(WAIT_READY)`，这是唯一完整退出路径 |
| `CommandReceiver.h:3-18` | `resetNavState()` 清 `inNav=false, cruiseOn=false`，释放地图/栅格资源，重置导航计时 |
| `DeviceControls.h:46-63` | BOOT 键：`bootPoll` 短按(<1200ms 松开)=返回 1 夜景隧道、长按(≥1200ms)=返回 2 触屏锁、休眠中按下=返回 3 唤醒。三档已占满 |
| `DeviceControlRuntime.h:30-36` | `controlBootTick()` 处理上述三种事件 |
| `IncomingCall.h:76-82` | 主页表盘长按选择器：`page==0 && !inNav && hold≥650ms && 位移<12` 触发；**巡航态 `inNav=true` 被挡住，该手势空闲** |
| `IncomingCall.h:120-128` | 来电长按接听：独立的 `touchHold`/`HOLD_MS`，发 `T,A` |
| `IncomingCall.h:94-119` | 松手分支：依次判定 music/gInstrument/weather 的 tap，再 `dragEnd()` |
| `NavigationPage.h:186-208` | `drawCruiseDashboard()` 每帧全清重绘：贴背景→红环→`drawStatus()`→layout0/1，末尾 `needFlush=true` |
| `NavigationPage.h:132-181` | 两套布局：layout0 车速+顶部限速+底部胶囊；layout1 车速原位+右上限速+底部里程胶囊(y=400)+顶部路名(y=46)/预警岛(y=42) |
| `Notifications.h:3-98` | `sendPendingAck()` 统一发各类通知；`pendingEvt` 发 `T,...`（触摸事件） |
| `MotoNavApp.swift:37-74` | App `onNotify` 解析所有通知，`T,` 分支已有 W/A/M 三个 case |
| `NaviBridge.swift:1010-1034` | `stopCruise()` / `endCruiseQuietly()` 是 App 侧完整巡航清理：停模拟器/高德引擎/定时器/定位、`cruising=false`、发 `#z,0` |

## 3. 用户已确认的决策

| # | 决策点 | 结论 |
|---|---|---|
| 1 | 板端触发入口 | **屏幕长按**：巡航页长按屏幕开始退出，圆环显示进度，长按满 **3 秒**退出；松手/移动即取消 |
| 2 | 二次确认 | **不要二次确认**——长按 3 秒本身就是防误触设计，到时直接退出 |
| 3 | App 状态同步 | **同步 App**：板子退出时发新通知，App 收到后走完整巡航清理，两端状态一致 |

## 4. 设计方案

### 4.1 总体思路

新增一个统一的 `cruiseExit()` 函数（固件侧），完成三件事：①本地完整清理并回首页表盘；②发 BLE 通知告知 App；③（App 侧）收到通知走 `stopCruise()` 等价清理。板端入口只负责"长按进度到 100% → 调 `cruiseExit()`"。

关键约束：`#z,0` **不能单独用作退出**——它不清 `inNav`、不回首页，会让板子卡在"仪表推断但 `inNav` 仍真"的半巡航态。必须复用 `resetNavState()` 的完整清理。

### 4.2 固件：长按状态机（新增，放 `IncomingCall.h` 的 `touchPoll` 内）

复用现有 `touchHoldAt`（按下时刻）、`touchX0/Y0`（按下坐标）、`touchX1/Y1`（当前坐标），新增两个全局量（放 `DeviceContext.h`）：

- `float cruiseExitHold = 0`：长按进度 0~1，供绘制层画圆环；非长按态恒为 0
- `bool cruiseExitFired = false`：本次触摸已触发退出的锁，防止 3s 后连续帧重复调用

判定条件（在 `touchPoll` 的 `n>0` 分支、`dialPicker` 判定之后插入，注意巡航页 `inNav=true` 不会触发表盘选择器）：

```
cruiseOn && page==0 && !callOn && !pairOn && !fxOn && !sliding
&& !deviceControls.locked        // 触屏锁定时不允许（与现有锁语义一致）
&& 位移(touchX1-touchX0, touchY1-touchY0) < 12   // 手指基本不动
```

满足时：`cruiseExitHold = constrain((now - touchHoldAt) / 3000.0f, 0, 1)`；当 `cruiseExitHold >= 1 && !cruiseExitFired` → `cruiseExitFired = true; cruiseExit();`。

不满足（含松手、移动、来电打断）时：`cruiseExitHold = 0`。松手分支（`touchPoll` 松开处）与 `controlCancelGestures()` 都要清零 `cruiseExitHold/cruiseExitFired`。

> 注意 `HOLD_MS` 的来电接听判定仍优先：来电时 `callOn=true` 已排除巡航长按，两条状态机不会打架。

### 4.3 固件：圆环进度提示（新增，放 `NavigationPage.h`）

在 `drawCruiseDashboard()` 末尾（layout0/1 画完之后、`needFlush=true` 之前）叠加：

```
if (cruiseExitHold > 0) drawCruiseExitProgress(cruiseExitHold);
```

`drawCruiseExitProgress(float p)` 设计（**实施修订**：方案拟用 `gfx->drawArc`，但工程里无此封装；且 `fillRingBand` 的 RingLUT 只覆盖半径 212~236，画内圈会空白）：
- 改用逐像素 API：整圈轨道 `fillAnnulus(rIn, rOut, C_TRACK)`，进度弧 `arcBand(a0, a1, rIn, rOut, C_CYAN)`（`arcBand` 要求跨度<180°，按每 120° 分最多 3 段画满 `p*360°`，顶部 0° 起顺时针）。
- **半径 r=126~138**（非原拟 150~162）：因 150~162 的顶部 y≈71~83 会压到顶部路名胶囊/限速牌(y<88)。126~138 时顶部 y≈95~107、底部 y≈359~371（避开里程胶囊 y>=390），且与中心车速大字(r<97)不相交；两套布局共用。
- 长按期间先用 `dimRect(CX-84,144,168,96,8,58)` 压暗车速大字区，再画环与文字（青 `C_CYAN`）；提示 `cnTextCentered(cn24, "松开取消·长按退出巡航", CX, 300, C_WHITE, 0.74f)`，百分比 `printCentered` 于 y=330。坐标均落在 r<233 安全区。
- 每帧全清重绘，弧不会累积残影；`cruiseExitHold=0` 后该函数不调用，下一帧全清自动消失。

### 4.4 固件：`cruiseExit()` 统一退出函数（新增，放 `CommandReceiver.h`，紧邻 `resetNavState()`）

```
void cruiseExit() {
  if (!cruiseOn && !inNav) return;
  stopArriveFx(); progReset();
  resetNavState();                       // 清 inNav/cruiseOn + 释放地图/栅格 + 重置导航计时
  cruiseExitHold = 0;                    // 实施修订：cruiseExitFired 保留 true 到松手分支再清，
                                         // 否则 inNav 变 false 后同一根手指会被误判为表盘长按选择器
  cruiseRoadResetScroll();               // 顺带复位巡航滚动状态（幂等）
  pendingEvt = "T,CE";                   // 通知 App 结束本次巡航会话（见 4.5）
  drawWaiting(bleConnected && bleAuthed ? WAIT_READY : WAIT_NOLINK);
  needFlush = true;
}
```

- 与 App 发 `C` 的既有路径**等价**：同样 `resetNavState()` + `drawWaiting()`，只是触发源不同 + 多一条 `T,CE` 通知。
- 新增声明写入 `src/core/FunctionDeclarations.h`。

### 4.5 BLE 通知：`T,CE`

- 复用现成的 `pendingEvt` 通道（`Notifications.h:90-94` 已统一 `txChar->notify()`），不新开 ACK 变量。
- 选 `T,CE` 而非新顶层前缀（如 `CE,1`）：App 侧 `T,` 分支已存在，加一个 case 即可，改动最小；`CE` = Cruise Exit，与现有 `T,W/A/M/P` 无冲突。
- 该通知**只在 BLE 已连接且已认证时**才有意义（`sendPendingAck` 本就有 `bleConnected && bleAuthed` 门控）；板端未连手机时 `cruiseExit()` 仍独立完成本地退出，通知自然发不出，不影响板端可用性。

### 4.6 iOS App：收到 `T,CE` 同步结束巡航

- `MotoNavApp.swift` 的 `onNotify` 中 `T,` switch 增加 `case "CE": NaviBridge.shared.cruiseEndedByDevice()`。
- `NaviBridge.swift` 新增 `func cruiseEndedByDevice()`：与 `stopCruise()` 等价的完整清理（`endCruiseQuietly()` + `resetState()` + `info = "巡航已由圆屏结束"`），但**不再回发 `C`**（板子已自行退出，回发 `C` 会再走一次 `resetNavState()`+`drawWaiting()`，虽幂等但多余）。
  - 实现要点：`endCruiseQuietly()` 内部已发 `#z,0`；板子此时 `cruiseOn=false`，收到 `#z,0` 只是再写一次 false，无害。若要绝对干净，可给 `endCruiseQuietly()` 加 `notifyDevice: Bool = true` 参数，此路径传 false；实施时按最小改动原则选择。
  - `SpeedSimulator` / `BuiltinCruiseSimulator` / `CruiseSimulator` 的停止都由 `endCruiseQuietly()` 已有逻辑覆盖，无需重复。
- `cruised` UI 状态（`navi.cruising` 是 `@Published`）置 false 后，"开始巡航/结束巡航"按钮与巡航控制卡自动回到未巡航态，无需额外 UI 改动。

## 5. 影响面与不改动项

**改动文件清单：**

| 文件 | 改动 |
|---|---|
| `src/core/DeviceContext.h` | 新增 `cruiseExitHold` / `cruiseExitFired` 两个全局量 |
| `src/pages/IncomingCall.h` | `touchPoll` 长按判定分支 + 松手/打断清零 |
| `src/pages/NavigationPage.h` | `drawCruiseExitProgress()` + `drawCruiseDashboard()` 末尾叠加 |
| `src/protocol/CommandReceiver.h` | 新增 `cruiseExit()` 函数 |
| `src/core/FunctionDeclarations.h` | 新增 `cruiseExit()` 声明 |
| `src/power/DeviceControlRuntime.h` | `controlCancelGestures()` 清零长按进度（防来电/唤醒残留） |
| iOS `MotoNavApp.swift` | `T,` switch 加 `case "CE"` |
| iOS `NaviBridge.swift` | 新增 `cruiseEndedByDevice()` |

**不改动**：BOOT 键三档语义、表盘长按选择器、滑动换页、两套巡航布局的数据绘制、`#z,1/#z,0` 既有命令、地图/栅格生命周期、`C` 命令既有路径、GPS 遥测链路。

## 6. 边界场景

| 场景 | 处理 |
|---|---|
| 未连手机时长按退出 | 本地 `cruiseExit()` 独立完成，`T,CE` 发不出，不影响板端 |
| 触屏锁定状态 | 判定排除 `deviceControls.locked`，锁定时长按无效（与现有锁语义一致） |
| 长按期间来电/配对/到达特效 | `callOn/pairOn/fxOn` 任一为真即清零进度，退出长按态 |
| 长按期间手指移动 >12px | 清零进度，交由 `dragMove` 走正常换页（长按与滑动互斥） |
| 3s 到后手指仍按住 | `cruiseExitFired` 锁死，连续帧不重复触发；松手后已回首页表盘 |
| App 收到 `T,CE` 但已在非巡航态 | `cruiseEndedByDevice()` 内部 `if !cruising return` 幂等保护 |
| 长按误触（<3s 松手） | 进度不到 1，不清状态、不回首页，巡航画面无变化 |

## 7. 自检项（实施后逐条核对）

- [ ] 全局 `cruiseExitHold/cruiseExitFired` 在按下、松手、`controlCancelGestures`、来电/配对/休眠三条打断路径都正确清零，无残留导致误退出
- [ ] 长按判定条件含 `cruiseOn && page==0 && !locked && 位移<12`，与表盘选择器(`!inNav`)、来电接听(`callOn`)三态互斥
- [ ] `cruiseExit()` 走 `resetNavState()` 完整清理，不止清 `cruiseOn`；结束后 `drawWaiting()` 回首页表盘
- [ ] 圆环进度画在圆形安全区（r<233），不压外圈红环、不与车速大字/胶囊打架；每帧全清重绘无累积残影
- [ ] `T,CE` 通知不与 `T,W/A/M/P` 冲突；App `onNotify` 的 switch 分支完整，`cruiseEndedByDevice()` 不回发 `C`
- [ ] 新函数声明进 `FunctionDeclarations.h`；无临时诊断代码残留；RGB565 颜色（无 24 位色）
- [ ] 所有改动仅静态自检，**助手不编译/不烧录**（项目铁律），待用户本地 `idf.py flash` + Xcode 验收

## 8. 验收项（用户本地）

1. 板子进入巡航页后，长按屏幕：出现圆环进度并随按住时间增长；<3s 松手进度消失、巡航画面无变化。
2. 长按满 3s：板子立即回首页表盘（非半巡航态），手指继续按住不重复触发。
3. 手机 App 同步退出：巡航按钮变"开始巡航"、控制卡回未巡航态、内置/路线模拟停止、`info` 显示"巡航已由圆屏结束"。
4. 未连手机时长按退出仍生效（本地清理独立）。
5. 触屏锁定时长按无效；长按中来电/滑动/短按松手均不误退出。
6. 两种巡航布局下圆环提示位置合理、不遮挡关键数据；无残影/黑块。
