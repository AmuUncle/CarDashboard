# PLAN-040 巡航页短按 BOOT 切换 DEMO / 真实数据

| 项 | 内容 |
|---|---|
| 编号 | PLAN-040 |
| 日期 | 2026-12-07 |
| 级别 | B（输入事件重新分流 + 巡航页运行时数据源切换，不动 BLE 协议/地图链路） |
| **状态** | 已实施（用户确认方案 A），静态自检通过，待烧录验收 |
| 关联 | PLAN-034 巡航精简仪表、PLAN-037 巡航 DEMO 模式、PLAN-039 七段数码管车速 |

## 1. 需求

当前 DEMO 由 `CRUISE_DEMO` 编译期宏决定：烧成 1 就一直是 DEMO，烧成 0 就一直是真实数据，无法在同一块板上现场对比。

用户要求：**在巡航界面短按 BOOT 键，在 DEMO 模式和真实模式之间切换**；长按仍保持原“触摸锁定”功能，其余界面短按 BOOT 仍保持原“隧道/夜景模式”功能。

## 2. 现状依据

- `DeviceControls::bootPoll()`（`DeviceControls.h:46`）：短按释放返回 `event==1` 并直接 `tunnel=!tunnel`；长按 1200ms 返回 `event==2` 切 `locked`；休眠中按下返回 `event==3` 唤醒。
- `controlBootTick()`（`src/power/DeviceControlRuntime.h:30`）是唯一调用点，主循环与开机动画循环都会调用。
- `CRUISE_DEMO`（`src/core/FirmwareConfig.h:16`）当前为 1；`setup()` 末尾据此直接 `inNav=true; cruiseOn=true` 开机进巡航（`MotoNav.ino:249`）。
- `drawCruiseDashboard()`（`src/pages/NavigationPage.h:62`）当前在 `#if CRUISE_DEMO` 下调用 `applyCruiseDemo()`，**直接覆写全局真实数据**（`speedKmh/hasCam/camLimit/camDist/cruiseDistM/cruiseDurS/cruiseRoadTxt/cruiseWarnTxt`）。
- 主循环 100ms DEMO 置脏和 stale 数据中断检测也都是编译期 `#if CRUISE_DEMO`，运行时切真实后 stale 检测必须恢复。

## 3. 方案（推荐 A）

### 3.1 模式状态与宏语义

- `DeviceContext.h` 巡航状态区新增运行期全局：
  ```cpp
  bool cruiseDemoOn = (CRUISE_DEMO != 0);
  ```
- `FirmwareConfig.h` 的 `CRUISE_DEMO` 语义调整为：**开机初始数据源**（1=开机进 DEMO 巡航，0=真实）；两种模式的代码都参与编译，运行期可切换。宏默认值保持 1。
- `setup()` 的 `#if CRUISE_DEMO` 开机进巡航逻辑保留，不再另外赋值。

### 3.2 BOOT 事件分流

- `FunctionDeclarations.h` 增加两个前置声明：
  ```cpp
  bool cruiseDemoShortPressArmed();
  void cruiseDemoToggle();
  ```
- `DeviceControls::bootPoll(bool held, uint32_t now, bool suppressTunnel=false)`：短按释放时若 `suppressTunnel==true`，只返回 `1`，**不翻转 `tunnel`、不发 `physicalChange()`**；其余事件（长按锁定、休眠唤醒）逐字节不变。
- `DeviceControlRuntime.h`：
  - 新增 `bool cruiseModeFeedback=false;`；`controlFeedbackUntil` 到期时同时清掉。
  - `controlBootTick()` 计算 `armed = cruiseDemoShortPressArmed()`，把结果传给 `bootPoll()`。
  - `event==1 && armed`：调 `cruiseDemoToggle()`，置 `cruiseModeFeedback=true`，不再改隧道模式。
  - `event==1 && !armed`：沿用原 `tunnel` 翻转（由 `bootPoll` 内完成）。
  - `event==2/3`：沿用原逻辑，并清 `cruiseModeFeedback`，避免提示串字。
- `controlDrawLock()` 的 1 秒反馈条按 `cruiseModeFeedback` 显示 `DEMO MODE` / `REAL MODE`，否则仍显示 `TOUCH LOCKED/UNLOCKED`。

### 3.3 快捷键生效范围

`cruiseDemoShortPressArmed()` 在 `NavigationPage.h` 定义（此处 `page/pairOn/callOn/fxOn/sliding` 均已就位）：

```cpp
return inNav && cruiseOn && page == 0 &&
       !pairOn && !callOn && !fxOn && !sliding && !deviceControls.asleep;
```

即：只有正在显示巡航仪表、且没有被配对/来电/到达特效/滑屏/休眠接管时，短按才切数据源；其余状态短按仍是夜景模式。

### 3.4 DEMO 数据不再污染真实数据

`applyCruiseDemo()` 改为每帧“临时覆盖 + 画完还原”：

- `NavigationPage.h` 定义 `CruiseDemoSnapshot`，保存上述 8 个全局量的当前值。
- `drawCruiseDashboard()`：
  1. 若 `cruiseDemoOn`，先 `save` 真实值，再 `applyCruiseDemo()`；
  2. 正常贴图、画车速/限速/路名；
  3. 函数末尾 `restore` 真实值（`drawCruiseDashboard()` 无提前 return，恢复点唯一）。
- 这样 BLE 下发的新数据始终写进真实全局量；切回真实模式立即显示刚收到的值，不会残留模拟车速/路名。
- `cruiseDemoToggle()` 翻转 `cruiseDemoOn`、把 DEMO 计时归零（切回 DEMO 从第 0 秒重播）、置 `navDirty=true`、设 1 秒模式反馈并打一条 `LOGI`。

### 3.5 常驻模式标识与刷新

- `drawCruiseDashboard()` 在左上安全区（`CX-132, 52`，约 46×18）画一枚小胶囊：DEMO=黄底深字 `DEMO`，真实=青底深字 `REAL`；用 ASCII 点阵，不依赖中文字库。
- 主循环：
  - `100ms` 置脏条件从 `#if CRUISE_DEMO` 改为运行期 `if (cruiseOn && cruiseDemoOn)`；
  - stale 数据中断检测改为 `if (!(cruiseOn && cruiseDemoOn) && inNav && conn && ...)`，即从 DEMO 切真实后，无 BLE 心跳会正常提示 `LINK LOST`，切回 DEMO 不再被盖。
  - 两处去掉 `#if` 条件编译，宏改为只决定初始值。

## 4. 不改的部分

- BLE 初始化、配对、校时、地图/栅格、`#CN/#CW/#JL/#v` 协议、开机 5~30s 流程。
- 长按 BOOT 触摸锁定、休眠唤醒、电源键短按息屏/亮屏。
- 非巡航页的 BOOT 短按夜景模式（逐字节等价）。
- DEMO 模拟数据内容、红环预合成背景、DSEG7 车速字模。

## 5. 风险与对策

| 风险 | 对策 |
|---|---|
| 巡航页短按被夜景模式误吞 | `bootPoll` 增加 `suppressTunnel` 参数，只在 `armed` 时吞掉；其余页面调用行为不变 |
| DEMO 覆写真实数据导致切回后显示假值 | 每帧 save/restore 真实全局量；BLE 始终写真实值 |
| 配对/来电/滑屏时误切模式 | `cruiseDemoShortPressArmed()` 全部排除 |
| 切真实后没有 BLE 心跳被 DEMO 逻辑屏蔽 | stale 检测改为运行期判断，真实模式恢复 |
| 新增函数落在 include 顺序之后 | 两个函数声明进 `FunctionDeclarations.h`；状态量放 `DeviceContext.h`，`controlDrawLock` 可见 |
| 局部擦除黑块 | 模式胶囊每帧随整屏重绘；反馈条沿用现有 `fillRoundRect`，无跨帧残留 |

## 6. 静态自检清单

- [ ] `CRUISE_DEMO=0/1` 两种宏值下，新增函数均参与编译、无未定义符号。
- [ ] `bootPoll` 新参数默认值保证唯一调用点以显式 `armed` 传入；长按/唤醒事件路径未改。
- [ ] `save/restore` 字段与 `applyCruiseDemo()` 写字段一一对应；`drawCruiseDashboard()` 无中途 return。
- [ ] 模式胶囊坐标落在 466 圆屏安全区，不与限速牌（x≈233,y=60）、DSEG7 车速（y≈150）重叠。
- [ ] `controlFeedbackUntil` 到期时 `cruiseModeFeedback` 被清零；长按后提示不串字。
- [ ] 新函数已进 `FunctionDeclarations.h`；颜色全为 RGB565；无局部擦除残留。

## 7. 验收清单（用户烧录后）

- [ ] 宏=1 烧录：开机仍直接进满数据 DEMO 巡航，左上角显示 `DEMO`。
- [ ] 巡航页短按 BOOT：提示条显示 `REAL MODE`，左上角变 `REAL`，数据切到手机实推；无手机时约 6s 后出现数据中断提示。
- [ ] 再短按 BOOT：提示条显示 `DEMO MODE`，左上角变 `DEMO`，模拟数据从第 0 秒重新开始（车速 0）。
- [ ] 长按 BOOT 仍切触摸锁定；非巡航页短按 BOOT 仍切夜景模式；休眠中按 BOOT 仍唤醒。
- [ ] 配对、来电、滑屏过程中短按 BOOT 不误切模式。
