# PLAN-037 巡航仪表 DEMO 模式（固件编译期宏，纯本地模拟数据）

| | |
|---|---|
| **日期** | 2026-12-07 |
| **状态** | 方案确认 → 已实施（待用户烧录验收） |
| **级别** | B（固件新增编译期宏 + 巡航页模拟数据源；不改协议、不动真实导航逻辑） |
| **台账** | T-039 |

## 1. 目标与验收

用户要"先不管实际数据"，只看巡航仪表的视觉布局效果——不连手机、不发 BLE、不跑 iOS 模拟器也能看到满数据的巡航页。方案在**固件**加一个编译期宏 `CRUISE_DEMO`：`CRUISE_DEMO=1` 时，巡航页所有数据（车速、限速牌、超速红环、前方预警、道路名、巡航里程/时长）全部由固件用 `millis()` 本地生成，**完全不依赖 BLE 和真实数据**；`=0`（默认）时代码路径与现在完全一致，真实功能零影响。

验收：
- `#define CRUISE_DEMO 1` 编译烧录后，**不连手机**，开机即显示巡航仪表，所有数据位都有模拟内容。
- 车速循环变化、超速红环能触发、预警/路名/里程都在动，可完整评估布局与视觉。
- `#define CRUISE_DEMO 0`（默认）编译时，真实巡航/导航行为与改动前逐字节等价。
- 用户本地 build + flash 验证（助手按约定不编译）。

## 2. 为什么用宏 + 固件模拟（而不是复用 PLAN-036 的 iOS 模拟巡航）

| 维度 | PLAN-036 iOS 模拟巡航 | 本方案 固件 DEMO 宏 |
|---|---|---|
| 依赖 | 要 Xcode 编译 App、规划路线、点按钮 | 只烧固件，开机即见 |
| 数据链 | 走完整 BLE 链路（App→固件） | 固件本地生成，绕开 BLE |
| 用途 | 验证整条链路端到端 | **只看界面效果**，最快 |
| 开关 | App UI 按钮 | 编译期宏，二选一 |

用户本次诉求是"只看效果"，固化在本地最省事，两者不冲突、可共存。

## 3. 设计

### 3.1 宏定义（`FirmwareConfig.h`）

```cpp
// PLAN-037：巡航仪表 DEMO 模式。1=固件本地生成全部模拟数据（不依赖手机/BLE），
// 0=真实数据（默认）。仅影响巡航页绘制，不动导航状态机与协议。
#define CRUISE_DEMO 0
```

放在 `FirmwareConfig.h`（该文件已被 `MotoNav.ino` 第一行 include，所有后续头可见）。

### 3.2 模拟数据源（新增 `CruiseDemo.h` 或在 `NavigationPage.h` 内）

一个函数 `applyCruiseDemo()`：在 `drawCruiseDashboard()` 最开头调用（仅 `#if CRUISE_DEMO`），用 `millis()` 覆写全局变量——这些变量本来就是 `#CN/#CW/#JL/#v` 写入的，DEMO 时由本地覆盖，绘制代码零改动：

| 数据项 | 全局变量 | 模拟规则 |
|---|---|---|
| 车速 | `speedKmh` | 按秒循环：0→40→70→95→60→0，每档 5s；95 档触发超速红环 |
| 限速牌 | `hasCam`, `camLimit`, `camDist` | `hasCam=true`, `camLimit=80`, `camDist` 从 900 递减到 0 循环 |
| 超速红环 | 由 `speedKmh > camLimit` 自动推出 | 车速 95 档 + 限速 80 → 自动亮 |
| 前方预警 | `cruiseWarnTxt[64]` | 轮换 "前方学校 300米" / "前方急弯 200米" / "前方测速 500米"（每 8s） |
| 道路名 | `cruiseRoadTxt[64]` | 轮换 "深南大道" / "人民路" / "建设路"（每 10s） |
| 巡航里程/时长 | `cruiseDistM`, `cruiseDurS` | 按已运行时长累加：`cruiseDistM = 运行秒数 × 18`，`cruiseDurS = 运行秒数` |

**已验证**：以上模拟中文字（深南大道、前方学校、急弯、测速、巡航等 38 字）全部在 cn24 字库（3733 字）内，不会缺字。

**时间基准**：用 `static uint32_t demoStart = millis()`（首次进入时记），所有数据按 `millis() - demoStart` 计算，周期循环、无堆分配、无浮点依赖。

### 3.3 进入巡航页

DEMO=1 时绕过 BLE，开机直接进巡航页。最小侵入：在 `setup()` 末尾（`MotoNav ready` 日志之后）加：

```cpp
#if CRUISE_DEMO
  inNav = true; cruiseOn = true; navDir = "S"; page = 0;
  navDirty = true;
#endif
```

- `cruiseOn=true` 让 `drawNavFrame()` 走 `drawCruiseDashboard()` 分支（第 69 行），彻底不进地图路径。
- `inNav=true` 满足主循环第 415 行 `inNav && navDirty && ... page==0` 的绘制条件。
- `page=0` 保证在主页绘制。

**开机等待**：开机动画最短 5s、最长 30s 强制退出（`MotoNav.ino:204-226`），不连手机约 30s 后自动进主循环显示巡航页——无需校时、不阻塞。**用户确认：不缩短开机等待**，`bootMaxMs` 保持原值不动。

**stale 覆盖**：数据中断检测（第 421 行）要求 `conn`（BLE 已连）才触发。不连手机时天然不触发；但 DEMO 下若连着手机、收不到真实心跳仍会盖 `drawStaleOverlay()`。稳妥起见 DEMO=1 时编译期屏蔽该检测。

### 3.4 持续重绘

`drawCruiseDashboard()` 每帧调用才会让模拟数据动起来。DEMO=1 时在主循环绘制段加一个定时置脏（如每 100ms），复用现有 `navDirty` 机制：

```cpp
#if CRUISE_DEMO
  static uint32_t demoDirtyAt = 0;
  if (millis() - demoDirtyAt >= 100) { demoDirtyAt = millis(); navDirty = true; }
#endif
```

放在 `// 4. 需要时重画导航画面` 之前。这样 10fps 刷新模拟数据，足够看效果且不空转。

## 4. 改动清单

| 文件 | 改动 |
|---|---|
| `src/core/FirmwareConfig.h` | 加 `#define CRUISE_DEMO 0` |
| `src/pages/NavigationPage.h` | `drawCruiseDashboard()` 开头加 `#if CRUISE_DEMO applyCruiseDemo(); #endif`；新增 `applyCruiseDemo()`（宏内编译） |
| `MotoNav.ino` | setup 末尾加 DEMO 进入巡航状态；主循环加 DEMO 定时置脏；stale 检测加 DEMO 屏蔽 |

**不改**：BLE 协议、命令解析、`DeviceContext` 结构、CMake、字库、背景图。

## 5. 明确不做的事

- 不改真实巡航/导航状态机（`CRUISE_DEMO=0` 时所有新增代码编译期消失）。
- 不模拟地图（巡航仪表本就不画地图）。
- 不模拟 BLE 连接状态栏（`drawStatus()` 现为空函数）。
- 不做运行时切换开关（这是编译期宏，改宏要重新编译）。

## 6. 风险与对策

| 风险 | 对策 |
|---|---|
| DEMO=1 开机要等 ~30s（ bootMaxMs 强制退出） | 用户确认**不缩短**；已核实开机动画最长 30s 自动退出、不阻塞，只是多等一会儿 |
| stale 覆盖模拟画面 | 编译期屏蔽 stale 检测（§3.3 已列） |
| 模拟数据污染真实状态 | 全部代码包在 `#if CRUISE_DEMO`，默认 0 时不编译、不生效 |
| `cruiseWarnTxt` 等缓冲写溢出 | 用 `snprintf` + `sizeof`，与现有 `#CN/#CW` 处理一致 |

## 7. 验收清单（用户执行，助手不编译）

- [ ] `CRUISE_DEMO=1` 编译通过、烧录后**不连手机**开机即见巡航仪表
- [ ] 车速 0→40→70→95→60 循环，95 档亮超速红环
- [ ] 限速牌 80、距离递减；前方预警、道路名、巡航里程/时长都在刷新
- [ ] 无 "数据中断/STOP NAV" 覆盖提示
- [ ] `CRUISE_DEMO=0` 编译时真实巡航/导航无回归
