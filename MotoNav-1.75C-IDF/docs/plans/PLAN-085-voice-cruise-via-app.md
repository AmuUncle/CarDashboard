# PLAN-085 语音「开启巡航」改为通知 App 启动

| 项 | 内容 |
|---|---|
| 任务 | T-135 |
| 状态 | 已实施，待用户烧录 + Xcode 实机验收（2026-12-15） |
| 改动范围 | 固件 `voice_ui.h`、`CommandReceiver.h`、`FunctionDeclarations.h`；iOS `MotoNavApp.swift`、`NaviBridge.swift`。不新增资源、不动分区 |

## 一、背景与问题

用户发现：语音「关闭巡航」有效，但「开启巡航」体验不完整。静态梳理两端链路后定位根因——**开关两条链路不对称**：

- **关闭**（完整闭环）：语音 id=9 → `cruiseExit()` → 完整清理 + 发 `T,CE` → App 收到 `cruiseEndedByDevice()` 同步收尾。
- **开启**（半通）：语音 id=8 → 旧 `cruiseStart()` → 只置板端 `cruiseOn/inNav` 标志、**不通知 App**。App 的 `cruising` 仍为 false，高德巡航引擎未启动、`cruiseTick` 未跑、`setPrecise` 未提，导致路名 / 电子眼预警 / 巡航里程时长（`#R` / `#CW` / `#JL` / `#k` / `#c`）全部不下发。板子停在"空壳巡航"——有背景和 `#v` 速度（TelemetryReporter 常驻推），但巡航信息全空。

关键事实：巡航数据来自 App 的 `startCruise()`（`NaviBridge.swift:970`）启动的高德引擎 + 定位 + 0.3s 定时器，板端无法自行产生。

## 二、方案（用户确认）

板子**不再自动进巡航界面**，语音「开启巡航」只发一条请求让 App 启动；App 真正启动成功后，由现有 `startCruise()` → `enterCruiseState()` 内的 `#z,1` 通知板子进巡航页。这样数据链路与界面状态天然一致，且**无需新增"成功确认"协议**（`#z,1` 即确认）。

与关闭链路形成对称：开=`T,CS` 请求 / `#z,1` 确认；关=`T,CE` 通知。

## 三、实现

### 固件侧

- `FunctionDeclarations.h`：新增 `void cruiseStartRequest();` 声明。
- `CommandReceiver.h`：实现 `cruiseStartRequest()`，仅 `pendingEvt = "T,CS";`（与 `cruiseExit()` 发 `T,CE` 完全同构）。`pendingEvt` 由 `sendPendingAck()` → `controlSendStatus()`（`Notifications.h:98`）在 loop 中发出；BLE 未连/未认证时自然不发。
- `voice_ui.h`：`VP_ID_CRUISE_ON` 分支由 `cruiseStart()` 改为 `cruiseStartRequest()`。板端不再置 `cruiseOn`，停在等待页/首页。
- 保留 `#z,1` → `cruiseStart()` 原路径不变（App 回送时走这里真正进巡航）。

### iOS 侧

- `MotoNavApp.swift`：`onNotify` 的 `T` 分派新增 `case "CS": NaviBridge.shared.cruiseStartByDevice()`。
- `NaviBridge.swift`：新增 `cruiseStartByDevice()`：
  - `cruising==true`（含模拟巡航）：补发 `#z,1` 幂等同步板子（板子可能因重连/重启丢了 `cruiseOn`），`info="巡航已在进行中"`；
  - 否则调 `startCruise()`：成功时其内部 `enterCruiseState()` 发 `#z,1` 让板子进巡航；失败（导航中 / 未认证 / 高德引擎无 key）时返回错误写入 `info`，**不发 `#z,1`**，板子停在等待页不误进。

## 四、时序与边界

1. 语音唤醒 → "开启巡航" → 板子发 `T,CS`，画面不变（不进巡航）。
2. App 收到 `T,CS`（BLE 通知回调，主线程）→ `cruiseStartByDevice()` → `startCruise()`。
3. 成功 → `enterCruiseState()` 发 `#z,1` → 板子 `cruiseStart()` → 进巡航页，数据随之齐备。
4. 失败 → 仅 App 侧 `info` 提示，板子保持等待页。
5. **循环风险**：`T,CS → #z,1 → cruiseStart()` 是期望的正向链路；`#z,1` 不会被 App 再当 `T,CS` 处理（两者不同命令），无循环。
6. **已认证前提**：`sendPendingAck()` 仅在 `bleAuthed` 后发 `T,CS`，故 App 收到时链路必然已认证，`startCruise()` 的认证依赖满足。

## 五、静态验证

- `git diff --check` 干净。
- 固件侧：复用 `tools/voice_preview/` host shim（同步快照 + 补 `cruiseStartRequest()` mock）zig c++ 编译零错误，13 帧渲染正常，确认 `voice_ui.h` 语法无误。
- App 侧：Swift 本机无 Xcode 无法编译；`MotoNavApp.swift`/`NaviBridge.swift` 括号平衡、`cruiseStartByDevice` 定义与调用符号一致、`#z,1`/`T,CS` 两端字符串一致。
- 固件与 App 均需用户本地编译 + 实机验证。

## 六、用户验收清单

1. 固件 `idf.py -p COM3 flash monitor` + iOS Xcode 编译安装。
2. 表盘/首页下说"开启巡航"：板子**停留在原界面**（不再瞬间跳进巡航空壳）。
3. App 收到请求后启动巡航（有高德 key + 定位）：App 显示"巡航中"，板子随后进巡航页，**路名 / 预警 / 里程齐备**。
4. 无高德 key 或导航中说"开启巡航"：App 提示失败，板子保持等待页不误进。
5. 已在巡航时再说"开启巡航"：板子（含重连后）保持巡航页，不重复初始化、无异常。
6. 语音"关闭巡航"：仍走 `T,CE` 全链路同步收尾，行为不变。
7. `$VP,8` 串口注入也可触发 `T,CS`（与语音识别同一入口）。
