# PLAN-066 Robot Face 闲时屏保（Screen Saver）

- 日期：2026-12-11
- 级别：B（新增全局状态机 + 主循环接线 + 新函数，跨 4 文件；不动 CMake / 库代码 / 表盘枚举）
- 关联任务：T-089
- 状态：方案确认（待用户点头后实施）

---

## 1. 需求

固件自动做"闲时检测"：在**未巡航、未导航、未改表盘（含 app 改）、未按键、未触摸**等一切人为操作之外，不定时弹出一个 Robot Face 表情当屏保：

- 纯黑底 + 一个随机表情（3× 放大居中，沿用表盘同款绘制）
- 单次持续时长**随机 10~30s**
- 到时自动返回原界面；**任何人为操作立即返回原界面**
- 默认闲时阈值 **60s + 随机抖动**，后续 app 可配置

### 已确认的四项决策（2026-12-11 用户拍板）

| 问题 | 决定 |
|---|---|
| 时长语义 | 单次显示随机 **10~30s**（含端点） |
| 闲时阈值 | 默认 **60s + 随机抖动**（触发点 60~90s 随机），后续 app 可配置 |
| 表情池 | **23 种全随机 1 个**（0~22，含 neutral） |
| 画面内容 | **纯黑底 + 表情**，不画时间、不画状态栏 |

---

## 2. 核心发现：复用现成的"人为活动"信号

项目已有 `IdlePowerOffTimer idlePowerOffTimer`（`DeviceContext.h:166`），它的 `since` 字段**就是"最后一次人为活动时间戳"**，已被下列路径维护：

| 人为动作 | 重置位置 |
|---|---|
| 触摸按下 | `DeviceControlRuntime.h:26` `controlTouchGate(down)` → `idlePowerOffReset` |
| BOOT 键事件 | `DeviceControlRuntime.h:33` `controlBootTick(event)` |
| 电源键短按 | `DeviceControlRuntime.h:63` `controlPowerKeyTick` |
| 配对 / 来电 / 拖拽 / 滑动 | `MotoNav.ino:379` `interacting` → `idlePowerOffDue()` 内部每帧重置 |
| 供电变化 / 导航状态变化 | `Battery.h:49` / `CommandReceiver.h:9` |
| **app 改表盘 `#DIAL`** | **当前没有** → 本方案补一处（见 §4.3） |

而 BLE 心跳 `P`、遥测 `#v`/`#GPS` 等**不重置**它——正好符合"这些不算人为、不打断屏保"的诉求。

**结论**：屏保闲时 = `now - idlePowerOffTimer.since`；屏保进行中若该 `since` 发生变化，即判定"有人为操作"→ 立即退出。零额外插桩，且天然与 5 分钟自动关机共用同一活动语义。

---

## 3. 状态机

```
        ┌───────────────── 人为操作 / 条件破坏 / 10~30s 到时 ───────────────┐
        │                                                                  │
        ▼                                                                  │
  ┌───────────┐   满足触发条件      ┌────────────┐                          │
  │ 待机 IDLE │ ──────────────────► │ 屏保 SHOW  │ ───── 到时/人为 ──────────┘
  └───────────┘  闲时≥60~90s随机     └────────────┘
        ▲                                  │
        └──────── 退出后重抽下一轮闲时阈值 ───┘
```

### 触发条件（全部成立才进 SHOW）

- `!deviceControls.asleep`
- `!inNav && !cruiseOn`（未导航、未巡航）
- `page == 0 && onWaitScreen`（在首页表盘画面）
- `!sliding && !dragging && !touchDown`（无手势/触摸）
- `!pairOn && !pairReq && !callOn && !fxOn`（无配对/来电/到达特效）
- `!dialPickerActive && !staleShown`（无表盘选择器/数据中断提示）
- `now - idlePowerOffTimer.since >= screenSaverNextIdleMs`（闲时达到本轮随机阈值）

### 退出条件（任一成立即回原界面）

- 显示时长到：`now >= screenSaverUntil`
- 人为操作：`idlePowerOffTimer.since != screenSaverStartSince`（触摸/按键/app 改表盘等）
- 条件破坏：休眠 / 进导航 / 巡航 / 离页 / 来电 / 配对 / 特效 / 打开选择器

---

## 4. 具体改动（4 个文件 + 1 个新文件）

### 4.1 新增 `src/power/ScreenSaver.h`（单编译单元内，放 HomePage.h 之后 include）

依赖：`face_t`/`face_init`/`face_tick`/`face_render`/`FACE_EMO_COUNT`/`FACE_FPS`（由 `robot_face.h`，HomePage.h 已引入）、`roboFaceBlit3x`（HomePage.h 全局函数）、`gfx`/`needFlush`/`idlePowerOffTimer`/各状态变量（DeviceContext.h 与各页面头）。

```cpp
#pragma once
// PLAN-066/T-089 Robot Face 闲时屏保。单编译单元：由 MotoNav.ino 在 HomePage.h 之后包含。
// 复用 idlePowerOffTimer.since 作为"最后人为活动"信号（触摸/按键/来电/导航已维护），
// app 改表盘由 dialStyleSet -> screenSaverKick 补一处重置。

// ---- 默认参数（后续 app 可配置；集中在此，便于将来加 BLE 命令改写）----
static uint32_t ssIdleMinMs   = 60000;   // 闲时下限 60s
static uint32_t ssIdleJitter  = 30000;   // 抖动 0~30s → 触发点 60~90s
static uint32_t ssShowMinMs   = 10000;   // 显示下限 10s
static uint32_t ssShowJitter  = 20000;   // 抖动 0~20s → 显示 10~30s
static const uint32_t SS_FRAME_MS = 33;  // 30fps 限帧

static bool     screenSaverOn          = false;  // 主循环据此跳过常规绘制
static bool     screenSaverRedrawPending = false;// 退出后强制重画一次原表盘
static uint32_t screenSaverStartSince  = 0;      // 进入时记录的 since（人为检测基准）
static uint32_t screenSaverUntil       = 0;      // 本次显示结束时刻
static uint32_t screenSaverNextIdleMs  = 0;      // 本轮闲时阈值（0=首轮待抽）
static uint32_t ssDrawAt               = 0;      // 限帧时间戳
static face_t   ssFace;                          // 屏保专用表情实例（不污染表盘 face）
static uint8_t  ssFb[FACE_FB_SIZE];              // 1024B 页格式帧缓冲（静态，无 PSRAM）

static uint32_t ssRand(uint32_t span) { return span ? esp_random() % (span + 1) : 0; }

// app 改表盘 / 其它需要"算作人为"的入口调用：重置活动信号 + 立即退出屏保
void screenSaverKick() {
  idlePowerOffReset(&idlePowerOffTimer, millis());
  screenSaverOn = false;
}

// 每帧状态推进（放在主循环 idlePowerOffDue 之后、绘制之前）
void screenSaverStateTick(uint32_t now) {
  if (screenSaverOn) {
    const bool humanActed = idlePowerOffTimer.since != screenSaverStartSince;
    const bool timedOut   = (int32_t)(now - screenSaverUntil) >= 0;
    const bool condBroken = deviceControls.asleep || inNav || cruiseOn ||
        page != 0 || !onWaitScreen || sliding || dragging || touchDown ||
        pairOn || pairReq || callOn || fxOn || dialPickerActive || staleShown;
    if (humanActed || timedOut || condBroken) {
      screenSaverOn = false;
      screenSaverRedrawPending = true;             // 下一帧强制重画原表盘
      screenSaverNextIdleMs = ssIdleMinMs + ssRand(ssIdleJitter);  // 重抽下一轮
    }
    return;
  }
  // 待机：检查触发条件
  if (deviceControls.asleep || inNav || cruiseOn || page != 0 || !onWaitScreen ||
      sliding || dragging || touchDown || pairOn || pairReq || callOn || fxOn ||
      dialPickerActive || staleShown) return;
  if (screenSaverNextIdleMs == 0)
    screenSaverNextIdleMs = ssIdleMinMs + ssRand(ssIdleJitter);
  if ((uint32_t)(now - idlePowerOffTimer.since) < screenSaverNextIdleMs) return;

  // 进入屏保：随机一个表情（0~22 全池）
  screenSaverOn = true;
  screenSaverStartSince = idlePowerOffTimer.since;
  screenSaverUntil = now + ssShowMinMs + ssRand(ssShowJitter);
  face_init(&ssFace, esp_random());
  face_set_emotion(&ssFace, (face_emotion_t)ssRand(FACE_EMO_COUNT - 1));
  ssDrawAt = 0;
}

// 每帧绘制（放在主循环常规绘制之后、刷屏之前；screenSaverOn 时覆盖整屏）
void screenSaverDraw(uint32_t now) {
  if (!screenSaverOn) return;
  if ((uint32_t)(now - ssDrawAt) < SS_FRAME_MS) return;
  ssDrawAt = now;
  face_tick(&ssFace, 1.f / FACE_FPS);
  face_render(&ssFace, ssFb);
  gfx->fillScreen(C_BLACK);
  roboFaceBlit3x(ssFb);                            // 复用表盘同款 3× 解包放大
  needFlush = true;
}
```

> 说明：`screenSaverOn` 为全局布尔（同 TU 可见），主循环用它跳过常规绘制；退出时 `screenSaverRedrawPending` 保证渐变速度表盘（有"速度不变就 return"的去抖）也能强制重画，不会留黑屏。

### 4.2 `MotoNav.ino`（3 处）

1. 顶部 include：在 `#include "src/pages/HomePage.h"`（现 `:33`）之后新增
   `#include "src/power/ScreenSaver.h"`（此时 `roboFaceBlit3x`、`face_*`、各状态变量均已就位）。
2. 主循环 `:386` 前（`idlePowerOffDue` 之后、绘制之前）插入：
   `screenSaverStateTick(millis());`
3. 常规绘制段 `:497-498` 改为带守卫：
   ```cpp
   if (screenSaverRedrawPending) { drawHomeClock(true); screenSaverRedrawPending = false; }
   else if (!screenSaverOn) { animateCat(); drawHomeClock(); }
   ```
   （屏保期间跳过表盘动画/猫，省 CPU 也避免覆盖；退出帧强制重画。）
4. 刷屏前 `:514` `drawAncsBanner();` 之后插入：
   `screenSaverDraw(millis());`
   （此时屏保最后落笔，覆盖状态栏/横幅/锁标，实现"纯黑底+表情"。）

### 4.3 `HomePage.h`（1 处）

`dialStyleSet()`（`:456`）内加一行 `screenSaverKick();`——覆盖**板端选择器**与 **BLE `#DIAL`** 两条改表盘路径，满足"哪怕通过 app 修改也算人为"。

### 4.4 `FunctionDeclarations.h`（3 处声明）

按项目硬规矩登记：`screenSaverKick()`、`screenSaverStateTick(uint32_t)`、`screenSaverDraw(uint32_t)`。

---

## 5. 影响评估

| 项 | 结论 |
|---|---|
| 内存 | 新增 `face_t`(≤512B) + 1024B fb + 若干状态量，**静态无堆、无 PSRAM** |
| Flash | 复用已 vendored 的 robot_face 库，零新增 |
| 性能 | 屏保 30fps，画 1024B 解包 + fillScreen + 整屏刷，与表情表盘同量级；屏保期间跳过常规表盘绘制反而更省 |
| 5 分钟关机 | 共用 `idlePowerOffTimer.since`，语义一致；屏保本身不算活动，不会阻止关机 |
| 表盘系统 | 不改枚举、不改 DIAL_COUNT、不改缩略图——屏保是独立覆盖层 |
| BLE 协议 | 不改 `#DIAL` 逻辑，只在 `dialStyleSet` 内加重置；心跳/遥测不受影响 |
| 锁屏徽标/横幅 | 屏保期间被覆盖，退出后随常规绘制恢复 |

---

## 6. 验收步骤（用户本地 `idf.py -p COM3 flash monitor`）

1. 首页表盘静置，不做任何操作：60~90s 后弹出纯黑底 + 一个像素表情（可能恰是 neutral 平静脸，因 23 种全随机）。
2. 计时：单次显示 10~30s 后自动回原表盘；多次观察时长有变化。
3. **人为打断**：屏保中轻点/滑动/按 BOOT 键 → 立即回原表盘（表盘指针/数字正常，无黑屏残影）。
4. **app 改表盘打断**：屏保中 BLE 发 `#DIAL,n` → 立即回原界面并切到新表盘。
5. **不触发场景**：导航中、巡航中、配对/来电页、打开表盘选择器、休眠时，均不弹屏保。
6. **回归**：5 分钟自动关机仍正常；表盘选择器、招财犬、表情表盘本身逻辑不受影响。

---

## 7. 回滚

删除 `ScreenSaver.h` 及 include、`MotoNav.ino` 三处接线、`HomePage.h` 一行 kick、`FunctionDeclarations.h` 三行声明即可，无 NVS/协议残留。

---

## 8. 待确认 / 后续

- **范围**：v1 仅在 `page==0` 首页表盘弹；其它页（音乐/天气/G 仪表）不弹。若想全页覆盖需扩展"返回原界面"的恢复逻辑。
- **app 可配置**：本版用默认常量并集中成变量，预留将来加 BLE 命令（如 `#SS,idleMin,jitter,showMin,showJitter,on`）改写；本次不实现该命令与 NVS 持久化。
- **neutral 出现**：23 种全随机意味着约 1/23 概率弹出平静脸（观感变化小），这是用户明确选择。
