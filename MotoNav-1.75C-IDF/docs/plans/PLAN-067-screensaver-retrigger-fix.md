# PLAN-067 屏保退出后立即重触发修复

- 日期：2026-12-11
- 级别：B-（单文件 `ScreenSaver.h` 逻辑修正，约 4 行；不动主循环接线 / 声明 / 库）
- 关联任务：T-090
- 状态：待验收（已按方案实施，未编译未烧录，待用户本地验证）

---

## 1. 问题

用户问「屏保会自动返回原界面吗？」静态核对发现：**返回机制存在，但退出后大概率下一帧立即重触发，原界面几乎看不到。**

## 2. 根因

屏保闲时判断用 `now - idlePowerOffTimer.since`（`ScreenSaver.h:53`），`since` 是「最后人为活动时间」。屏保显示期间**不是人为操作，不重置 `since`**。退出时（`ScreenSaver.h:40-44`）只重抽了 `screenSaverNextIdleMs`，却没更新基准：

```
t=0    最后人为活动，since=0
t=70s  闲时达阈值(60~90s) → 屏保触发
t=100s 显示 30s 到时退出，重抽新阈值 60~90s
       此刻 now-since=100s，大概率 ≥ 新阈值
下一帧 :387 stateTick 立即再满足触发 → screenSaverOn=true
        :500 drawHomeClock(true) 画一帧原表盘
        :518 screenSaverDraw 又覆盖成屏保
```

结果：屏保连续播放，原界面只闪一帧或不显示；即使偶尔不立即重触发，返场间隔也从「屏保触发前」算起，比预期短。

## 3. 为什么不能直接重置 `idlePowerOffTimer.since`

5 分钟自动关机（`idlePowerOffDue`）也基于 `since`。退出时重置它等于「屏保算作人为活动」，会把关机时间顺延，违背 PLAN-066 §5「屏保本身不算活动、不阻止关机」的约定。故需独立基准。

## 4. 修复方案（仅 `src/power/ScreenSaver.h`）

新增一个「上次屏保退出时刻」变量，待机判断取「人为活动时间」与「上次退出时刻」的较晚者作闲时基准；退出时记录该时刻。

### 4.1 新增状态变量（`:20` 状态区）

```cpp
static uint32_t screenSaverLastExitAt = 0;   // 上次屏保退出时刻（闲时基准，独立于关机计时）
```

### 4.2 退出分支加一行（`:40-44` 内）

```cpp
    if (humanActed || timedOut || condBroken) {
      screenSaverOn = false;
      screenSaverLastExitAt = now;                                // 新增：闲时从"本次退出"重新起算
      screenSaverRedrawPending = true;
      screenSaverNextIdleMs = ssIdleMinMs + ssRand(ssIdleJitter);
    }
```

### 4.3 待机判断改基准（`:53`）

```cpp
  // 取"最后人为活动"与"上次屏保退出"中较晚者，避免退出后立刻重触发
  const uint32_t idleBase = screenSaverLastExitAt > idlePowerOffTimer.since
                            ? screenSaverLastExitAt : idlePowerOffTimer.since;
  if ((uint32_t)(now - idleBase) < screenSaverNextIdleMs) return;
```

## 5. 正确性说明

| 场景 | 行为 |
|---|---|
| 首次开机（无退出记录） | `screenSaverLastExitAt=0`，`idleBase` 取 `since`（人为活动），行为不变 |
| 屏保退出后 | `idleBase=退出时刻`，必须再闲 60~90s 才重触发 → 原界面至少显示一个完整闲时间隔 |
| 屏保退出后人又操作 | `since` 更新为新活动时刻，`since > lastExitAt` → 基准取 `since`，人为优先 |
| 进导航/巡航/休眠打断 | 同样记 `lastExitAt`，返回后重新计闲时；条件破坏期间 stateTick 直接 return 不触发 |
| 5 分钟关机 | `idlePowerOffTimer.since` 全程未被本方案触碰，关机语义不变 |

## 6. 影响评估

- 内存：+4 字节静态变量，无堆、无 PSRAM
- Flash / CMake / BLE / 表盘系统 / 库：均无改动
- 主循环接线：无改动（`screenSaverStateTick` 调用位置不变）

## 7. 验收步骤（用户本地 `idf.py -p COM3 flash monitor`）

1. 首页静置，60~90s 弹出屏保
2. 屏保显示 10~30s 后**自动返回原表盘**，且原表盘**持续可见**（不再立刻被屏保覆盖）
3. 返回后需再静置 60~90s 才弹下一次（计时明显重置）
4. 屏保中人为操作立即返回，返回后同样重新计闲时
5. 5 分钟自动关机仍正常（未被屏保顺延）
6. 回归：导航/巡航/配对/来电/选择器/休眠不弹屏保

## 8. 回滚

删除 `screenSaverLastExitAt` 变量、退出分支那一行、待机判断改回 `idlePowerOffTimer.since` 即可，3 处改动，无残留。

## 9. 用户确认记录

2026-12-11 11:25 用户「一起做」确认，已按 §4 实施 3 处改动：新增 `screenSaverLastExitAt`、退出分支记 `now`、待机判断取较晚基准。静态自检：3 处引用齐全、`idlePowerOffTimer.since` 未被触碰。未编译未烧录，待用户本地验证。
