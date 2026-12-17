# PLAN-082 行车电脑 + 驾驶动态 App

- 状态：已实施，待用户编译烧录验收（2026-12-17）
- 目标：作为应用中心第 2、3 格，把**已采但没好好用**的速度积分与 IMU 数据做成两个驾驶向 app
- 约束：遵守项目铁律——所有文字用 `cn24`（含数字用 `cnNumber`/`cnText`，车速大字可例外用 `spd80`）；右滑返回；主页上滑进 APPS、APPS 下滑回主页；助手不编译/不烧录/不提交

---

## 1. 背景与可行性

两个 app 的数据**全部现成**，不需要新增传感器、协议或 iOS 改动：

| 数据 | 来源 | 现状 |
|---|---|---|
| 车速 | BLE `#v,<kmh>`（`CommandReceiver.h:351`）→ `speedKmh`（整数，-1=无数据） | 导航页已用，app 可直接读全局变量 |
| 数据有效性 | `lastRxMs` / `speedAt`（`DeviceContext.h:153,158`） | 可判断断流 |
| IMU 三轴 | QMI8658 FIFO → `gInstrumentTick()` → `gOutput` | 采样代码保留，但**只在特定页面激活** |
| G 峰值 | `gOutput.accel/brake/left/right`（fmax 累积峰值） | 现成，未展示 |
| G 轨迹 | `gOutput.trail[100]`（环形缓冲，lateral/longitudinal） | 现成，未展示 |
| 校准/有效位 | `gOutput.valid`、`gEstimator.available` | 需处理"未校准"态 |

### 关键约束（必须解决，否则做出来没数据）

1. **IMU 激活条件**：`MotoNav.ino:483` 当前是
   `gInstrumentTick(!asleep && (inNav || cruiseOn || page==3))`。
   新驾驶动态页（page 7）不在其中 → 进入后 IMU 不采样 → 无 G 值。
   **必须把 `page==7` 加进激活条件。**
2. **校准可见性**：`DeviceInstruments.h:210` 的 `visible=page==3&&!asleep` 用于自动校准，
   需同步改成 `page==3 || page==7`，否则 app 页里不触发静止校准。
3. **校准态**：`gOutput.valid=false` 时（未校准/运动中）G 值不可信，UI 必须显示"请静止校准"而不是乱跳数字。
4. **速度积分精度**：`#v` 约 1Hz、整数 km/h，属粗采样；里程/均速是**估算值**，UI 要标注"估算"，不做高精度承诺。

---

## 2. 页面与导航接线

页面分配：`page 6` = 行车电脑，`page 7` = 驾驶动态。全局 `page` 变量的 `renderPage()` 分支目前只用到 0~5，6/7 空闲可用，**无需改动页面框架**（`PageRegistry` 是另一套 ui::Page 框架，与全局 `page` 无关，不受影响）。

需要改动的文件（按依赖顺序，均为单编译单元内 include）：

| 文件 | 改动 |
|---|---|
| `src/pages/TripComputer.h` | **新建**，行车电脑绘制与采样 |
| `src/pages/DrivingDynamics.h` | **新建**，驾驶动态绘制 |
| `src/pages/AppCenter.h` | slot 1 → `page=6`，slot 2 → `page=7`（slot 0 资源监控不变） |
| `FixedPageLayout.h` | 水平分支加 `page==6/7 && sign>0 → page4`（右滑回 APPS，遵守铁律） |
| `src/pages/PageNavigation.h` | `renderPage()` 加 `p==6/7` 分支；`slideCommit()` 加 page6/7 静态页处理 |
| `MotoNav.ino` | include 两个新头文件（顺序：PageNavigation 之后）；`gInstrumentTick()` 激活条件加 `page==7` |
| `DeviceInstruments.h` | `visible` 条件加 `page==7`（校准可见性） |

右滑返回统一回 `page4`，手势铁律不变。新页面为静态页：只在 `controlWakeFrame` 重绘 + 自身低频 tick，不进每帧全量重绘。

---

## 3. 行车电脑（Trip Computer，page 6）

### 3.1 显示指标

| 指标 | 计算 | 说明 |
|---|---|---|
| 本次里程 | `Σ (v_prev+v_cur)/2 × dt / 3600` km | 梯形积分；`dt` 用速度更新间隔 |
| 平均车速 | `里程 / 有效行驶时长 × 3600` km/h | 只统计有效速度段 |
| 最高车速 | `max(speedKmh)` | 本次行程峰值 |
| 行驶时长 | 有效速度累计秒数 | 断流期间不累加 |
| 0–100 加速 | 速度首次从 <2 升到 ≥100 的耗时 | 无 100km/h 则显示 `--` |

### 3.2 数据有效性规则（防止虚增里程）

- `speedKmh < 0` 或 `millis()-speedAt > 3000`：视为**无效**，暂停积分，不计时长。
- 速度跳变（相邻两次差 > 80 km/h 且 dt<1s）：视为干扰，丢弃该次增量。
- 首次进入 app：从当前 `speedKmh` 起算，不追溯历史。

### 3.3 状态与持久化

- 行程状态：`tripActive / tripPaused / tripIdle`，随 BLE 连接与速度有效性切换。
- 断连或进入屏保：暂停积分；重连后**继续本次行程**（不自动清零）。
- NVS（`Preferences "motonav"`）：保存 `tripBest001`（最佳 0–100，毫秒）与 `tripTotalKm`（累计里程，可选）。
- 清零：app 内点按"清零"区（左下角）重置本次行程；长按可确认，防误触。

---

## 4. 驾驶动态（Driving Dynamics，page 7）

### 4.1 显示指标

- **G–G 图**：横轴横向 G、纵轴纵向 G，同心圆网格（0.5/1.0/1.5g），`gOutput.trail` 轨迹渐隐，当前点高亮。
- **四向峰值**：加速 `gOutput.accel`、制动 `gOutput.brake`、左转 `gOutput.left`、右转 `gOutput.right`（单位 g）。
- **事件计数**：急加速（纵向 >0.4g）、急刹（<−0.5g）、急弯（横向 >0.5g），上升沿计数 + 0.3s 去抖。
- **状态行**：`未校准 / 校准中 / 就绪 / 数据中断`，由 `gOutput.valid`、`gState` 推导。

### 4.2 校准流程（复用现有机制，不重造）

- 进入 page 7 时若 `valid=false`，显示"请保持静止 3 秒完成校准"。
- 复用 `AutoMount::poll` + `CalibrationWindow`：静止 3s 自动校准，`gState` 走既有状态机。
- 不提供 app 内手动校准入口（避免与 `#GC` 协议冲突）；异常时提示用 BLE `#GC?` 查询或 App 端校准。

### 4.3 计数去抖

```cpp
// 上升沿 + 保持时间：进入阈值且持续 >=300ms 计 1 次，回落阈值 0.2g 以下才允许再次触发
if (!evtArmed && accel > 0.4f && now - evtStart >= 300) { ++cntAccel; evtArmed = true; }
if (evtArmed && accel < 0.2f) evtArmed = false;
```

---

## 5. UI 设计（详见配套 HTML 预览）

设计语言参考市面主流汽车 HMI（特斯拉/蔚来/保时捷 Sport Chrono）：黑底、单一青色主色、大号数字、细环仪表、卡片分区、留白充足。

### 5.1 行车电脑
- 标题"行车电脑"（`cn24`，视觉中心 y≈78）
- 上半部：细弧进度环（复用 ringLut 或自绘小环），环心大数字"本次里程 XX.X km"
- 下半部：2×2 数据卡（均速 / 最高速 / 时长 / 0–100），标签灰、数值大
- 左下角：清零按钮；右下角：`估算` 小字标注

### 5.2 驾驶动态
- 标题"驾驶动态"
- 中央：G–G 圆形网格 + 轨迹（青色渐隐）+ 当前点（亮青/红）
- 四周：加速(上)/制动(下)/左转(左)/右转(右) 峰值
- 底部：三类事件计数 + 校准状态行

### 5.3 字体与配色（铁律）
- 所有文字/数字 `cn24`；车速/里程大字可用 `spd80`（用户已指定的七段数字例外）。
- 配色沿用项目常量：`C_CYAN` 主、`C_GREEN` 正常、`C_RED` 异常、`C_GREY` 标签、`C_WHITE` 数值。

---

## 6. 风险与缓解

| 风险 | 缓解 |
|---|---|
| 速度 1Hz 导致里程误差 | 梯形积分 + 标注"估算"；不承诺仪表级精度 |
| IMU 未校准乱跳 | `valid=false` 时只显示状态提示，不画数值 |
| 新页加进 `gInstrumentTick` 增加功耗/CPU | 仅在 page7 激活；离开即停（active 条件自动失效） |
| G 页屏蔽但采样打开 | 与现有 G 页代码共存，不复用其页面绘制，只复用采样数据 |
| 右滑返回被误触 | 沿用现有 DRAG_START 阈值与铁律，不新增手势 |

## 7. 验收标准

1. APPS 第 2/3 格点击进入，右滑回 APPS；主页上滑/APPS 下滑不受影响。
2. 行车电脑：模拟速度（`$SPD` 串口）下里程递增、均速/最高速/时长/0–100 正确；断流 3s 暂停。
3. 驾驶动态：校准后 G–G 图有轨迹、四向峰值与事件计数随动作变化；未校准时只显示提示。
4. 所有文字为 `cn24` 真点阵，无 6×8 小字；无黑边/裁切。
5. `git diff --check` 干净；静态检查通过（编译烧录由用户完成）。

## 8. 实施记录（2026-12-17 完成）

1. ✅ 新建 `src/pages/TripComputer.h`（248 行）、`src/pages/DrivingDynamics.h`（181 行）。
   - 行车电脑：梯形积分里程/均速/最高速/时长/0-100（保留）、双击确认清零；NVS 存最佳 0-100 与累计里程。
   - 驾驶动态：G-G 网格+渐隐轨迹+当前点、四向峰值、三类事件计数（瞬时 lateral/longitudinal 去抖）、校准状态行。
2. ✅ 接线：
   - `AppCenter.h` slot1→page6、slot2→page7（slot0 资源监控不变）；include 两个新头。
   - `FixedPageLayout.h` 水平分支 `page5/6/7 && sign>0 → page4`（右滑回 APPS，导航铁律）。
   - `PageNavigation.h` 前向声明 + `renderPage` 加 p6/p7 + `slideCommit` 静态页处理。
   - `IncomingCall.h` 前向声明 `TripComputer::tap` + page6 tap 分发（清零区点按）。
   - `MotoNav.ino` include 顺序说明 + `gInstrumentTick` 激活加 page7 + 两个 tick 调用 + page6(1s)/page7(100ms) 帧刷新。
   - `DeviceInstruments.h` 校准 visible 加 page7。
3. ✅ 静态检查：`git diff --check` 干净；函数签名/前向声明/符号可见性核对通过；字体铁律核对（新文件全部 cn24，无 printCentered）。
4. ⏳ 待用户编译烧录验收（助手按铁律不编译/不烧录/不提交）。验收后更新 TASKS.md 与长期记忆。

**实施期修正**：事件去抖原用 `gOutput.left/right`（fmax 累积峰值，永不回落会导致只计一次），改为当前瞬时 `fabsf(gOutput.lateral)`。
**设计取舍**：清零用「双击确认」替代方案里的「长按确认」——tap 回调只给坐标不含按压时长，双击防误触效果等价。
