# PLAN-064 robot-face 表情表盘改为「neutral 待机 + 随机插播」逻辑

- 日期：2026-12-10
- 级别：B（行为逻辑变更，单文件 HomePage.h）
- 关联任务：T-087
- 编号说明：起草时 PLAN-063/T-086 被并发任务占用，本案顺延为 PLAN-064/T-087
- 前置方案：PLAN-062（robot-face 表情表盘，已实施、待验收）
- 状态：方案确认

## 1. 背景与目标

PLAN-062 实施的表盘当前逻辑是：23 种情绪（含 neutral）一起洗牌，每 **10 秒**硬切下一个，neutral 只是普通一员，没有"默认态"概念。

用户希望改为**待机 + 插播**的两段式节奏：

> 默认显示 neutral → 随机等待 10~60s → 冒一个非 neutral 表情显示 8s → 回 neutral → 开启新一轮循环

## 2. 已确认的三项参数（19:55 用户逐项确认）

| 问题 | 决定 |
|---|---|
| "随机时间 10~60s"指哪段 | **neutral 待机时长**（不是表情显示时长） |
| "显示完成"的粒度 | **单个表情显示完就回 neutral**（不是 22 种整轮播完才回） |
| 插播表情显示多久 | **固定 8 秒** |

补充沿用 PLAN-062 的既有决策：插播表情从 22 种非 neutral 中**洗牌不重复**轮播，一轮（22 个）播完重新洗牌。

## 3. 新逻辑（状态机）

两态循环：

```
[neutral 待机] --(随机等 10~60s)--> [插播表情] --(固定 8s)--> [neutral 待机] --(重新随机 10~60s)--> ...
```

- **待机态**：显示 `FACE_EMO_NEUTRAL`，持续本次随机出的 `waitMs`
- **插播态**：显示洗牌序列里的下一个非 neutral 表情（1~22），持续 8000ms
- 插播结束回待机时**重新随机** `waitMs`，形成每一轮等待时长都不同
- 洗牌序列取完 22 个后重洗，避免连续重复

## 4. 具体改动（仅 `HomePage.h`，robot-face 状态区 + 三个函数）

### 4.1 状态变量区（`:157-162`）

```cpp
// 改：洗牌序列只装非 neutral 的 22 种，容量从 23 缩到 22
static uint8_t roboFaceShuffleSeq[FACE_EMO_COUNT - 1];   // 存 1..22
static int roboFaceShuffleIdx = FACE_EMO_COUNT - 1;      // ==22 表示需要重新洗牌
static bool roboFaceInserting = false;                   // 新增：false=neutral待机 / true=表情插播中
static uint32_t roboFaceWaitMs = 10000;                  // 新增：本次 neutral 待机时长（10~60s）
// 保留：roboFaceSwitchAt（阶段起点时间戳）、roboFaceDrawAt（30fps 限帧）、roboFaceReady
```

新增常量（放在状态变量附近）：

```cpp
static const uint32_t ROBO_WAIT_MIN_MS = 10000;   // 待机下限 10s
static const uint32_t ROBO_WAIT_SPAN_MS = 50001;  // 随机跨度，10s + [0,50000] = 10~60s（含端点）
static const uint32_t ROBO_INSERT_MS    = 8000;    // 插播固定 8s
```

### 4.2 `roboFaceShuffle()`（`:174-183`）

洗牌值从 `0..22` 改为 `1..22`（跳过 neutral=0），循环上界从 `FACE_EMO_COUNT` 改为 `FACE_EMO_COUNT - 1`：

```cpp
const int ROBO_INSERT_COUNT = FACE_EMO_COUNT - 1;  // 22 种非 neutral
for (int i = 0; i < ROBO_INSERT_COUNT; ++i) roboFaceShuffleSeq[i] = (uint8_t)(i + 1);
for (int i = ROBO_INSERT_COUNT - 1; i > 0; --i) {
  const int j = esp_random() % (i + 1);
  const uint8_t t = roboFaceShuffleSeq[i];
  roboFaceShuffleSeq[i] = roboFaceShuffleSeq[j];
  roboFaceShuffleSeq[j] = t;
}
roboFaceShuffleIdx = 0;
```

### 4.3 新增内部函数 `roboFaceRandomWait()`（紧跟 shuffle 之后）

文件内私有 `static`，不进 `FunctionDeclarations.h`（无跨 TU 调用）：

```cpp
static uint32_t roboFaceRandomWait() {
  return ROBO_WAIT_MIN_MS + (esp_random() % ROBO_WAIT_SPAN_MS);
}
```

### 4.4 `roboFaceEnter()`（`:186-192`）

进入时设 neutral 待机态、抽第一次等待时长（不再一进来就设表情）：

```cpp
face_init(&roboFaceMain, esp_random());
roboFaceShuffle();
face_set_emotion(&roboFaceMain, FACE_EMO_NEUTRAL);   // 改：默认 neutral
roboFaceInserting = false;                            // 新增
roboFaceWaitMs = roboFaceRandomWait();                // 新增
roboFaceSwitchAt = now;
roboFaceDrawAt = 0;
```

### 4.5 `roboFaceTick()`（`:211-225`）

把"每 10s 切下一个"改为按当前态分支切换：

```cpp
face_tick(&roboFaceMain, 1.f / FACE_FPS);
const uint32_t elapsed = (uint32_t)(now - roboFaceSwitchAt);
if (!roboFaceInserting) {
  // 待机：等够随机时长 → 插播一个非 neutral 表情
  if (elapsed >= roboFaceWaitMs) {
    if (roboFaceShuffleIdx >= ROBO_INSERT_COUNT) roboFaceShuffle();
    face_set_emotion(&roboFaceMain,
                     (face_emotion_t)roboFaceShuffleSeq[roboFaceShuffleIdx++]);
    roboFaceInserting = true;
    roboFaceSwitchAt = now;
  }
} else {
  // 插播：8s 后回 neutral，重抽等待时长
  if (elapsed >= ROBO_INSERT_MS) {
    face_set_emotion(&roboFaceMain, FACE_EMO_NEUTRAL);
    roboFaceInserting = false;
    roboFaceWaitMs = roboFaceRandomWait();
    roboFaceSwitchAt = now;
  }
}
// 下方 face_render / fillScreen / blit3x / drawStatus / needFlush 全部不变
```

## 5. 影响评估

- **渲染路径不变**：`face_tick` 30fps 限帧、`face_render` 解包 3× blit、`drawStatus`、`needFlush` 全部原样，只改"何时 set_emotion"。
- **缩略图不受影响**：`dialPickerCapture` 用独立 `roboFaceThumb` 固定 HAPPY 表情，不读主状态机，选择器里仍是稳定卡通眼。
- **BLE / 枚举 / CMake 不动**：`DIAL_ROBO_FACE=11`、`#DIAL,11`、7 个独立 TU 全部不变。
- **内存不增**：数组从 23B 缩到 22B，新增 2 个状态变量（1B bool + 4B uint32），净变化可忽略，仍无堆/PSRAM。
- **时间溢出安全**：`elapsed` 用 `(uint32_t)(now - switchAt)` 无符号回绕，与项目其他地方一致。
- **rude 表情**：洗牌仍含 16 号 flip_off / 17 号 swear（用户此前未要求过滤，维持现状）。

## 6. 验收步骤（用户本地 build + flash）

1. 长按主页切到 Robot Face，确认**首先显示的是平静脸（neutral）**，不是随机表情。
2. 静待观察：neutral 停留后在 **10~60s** 之间切到某个表情；多次循环确认每次等待时长不同。
3. 该表情显示约 **8s** 后自动回到 neutral。
4. 连续观察 22 次插播，确认 22 种非 neutral 表情都出现过、一轮内无重复，之后重新洗牌。
5. 打开表盘选择器看缩略图：仍是固定 HAPPY 卡通眼，不随主表情机变化。
6. BLE `#DIAL,11` 切入验证正常。

## 7. 回滚

只改 `HomePage.h`，按 §4 逆向恢复即可（把洗牌值改回 `0..22`、Tick 分支改回每 10s 硬切）。无第三方库、CMake、协议变更，回滚风险低。

## 8. 用户确认记录

- 19:55 用户提出改显示逻辑；助手读源码确认当前为"23 种洗牌每 10s 硬切"。
- 19:56 用户确认：随机 10~60s = neutral 等待时长；单个表情显示完即回 neutral；插播固定 8s。
- 方案确认后实施，实施完待用户本地 flash 验收。
