#pragma once
// 方案 B：基于 ESP-IDF idle hook 的轻量 CPU 占用率统计（零 runtime-stats 开销）。
//
// 原理：两个核各有 idle task，进 idle 时会回调注册的 hook。单位时间内"进入 idle 的
//       tick 数"占总 tick 数（tick_rate × 核数）的比例即空闲率，CPU 占用 = 100 - 空闲率。
//
// ★关键坑（曾导致 CPU 恒 0）：idle hook 是"idle task 每循环调一次"，不是"每 tick 一次"。
//   核空闲时 idle task 在 loop 里空转，一秒可调几万次，远超 tick_rate(1000)。若把回调
//   次数直接当 tick 用，dIdle >> dTick*2 → idlePct 被 clamp 到 100 → CPU 恒 0。
//   故 idleCb 内做 per-tick 去重：每核每 tick 最多计 1 次，使 dIdle ∈ [0, dTick*2]。
//
// 语义：显示"双核平均占用"（0~100）。两核全忙=100，全闲=0，一忙一闲≈50。
//
// 关键：不定义裸 vApplicationIdleHook（那会与 ESP-IDF 的 esp_vApplicationIdleHook
//       及 task WDT 喂狗冲突）。改用 esp_register_freertos_idle_hook_for_cpu()，
//       与 WDT 已有回调共存。回调必须极轻——只做 volatile 自增与 tick 比较。
// 注：本 header 的 static 状态依赖本项目"单编译单元"结构；若改成多 TU include 需外置。
//
// 用法：
//   1) 启动时调一次 cpuMonInit()（建议放 setup()/app_main 早期）。
//   2) 界面每秒读 cpuUsagePercent() 显示；内部自采样，无需外部维护时间基准。
#include <stdint.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_freertos_hooks.h>

namespace CpuMonitor {

// 每核"处于 idle 的 tick 数"（volatile：hook 在各自核 idle 上下文写，主循环读）。
static volatile uint32_t s_idleCount[2] = {0, 0};
// 每核上次计数的 tick：同一 tick 内 idle hook 被狂调多次，只记第一次（per-tick 去重）。
static volatile uint32_t s_idleTick[2] = {0, 0};

// idle 回调：极轻，仅在同一 tick 内首次进入时自增，返回 true 保持常驻（false 会被摘除）。
static bool idleCb(void) {
  const int core = xPortGetCoreID();
  if (core >= 0 && core < 2) {
    const uint32_t tick = (uint32_t)xTaskGetTickCount();
    if (tick != s_idleTick[core]) {       // 新 tick 才计一次；同 tick 重复回调忽略
      s_idleTick[core] = tick;
      ++s_idleCount[core];
    }
  }
  return true;   // 常驻
}

static bool s_inited = false;

// 在 app_main/setup 早期调用一次。注册失败不影响其它功能，只是 CPU 显示恒为 0。
inline void init() {
  if (s_inited) return;
  s_inited = true;
  esp_register_freertos_idle_hook_for_cpu(idleCb, 0);
  esp_register_freertos_idle_hook_for_cpu(idleCb, 1);
}

// 采样窗口：读取当前 tick 与 idle 计数，算出上一窗口的 CPU 占用百分比（0..100）。
// 首次调用返回 0，之后每次调用都以"距上次调用"为窗口。建议每秒调一次。
inline int sample() {
  const uint32_t nowTick = (uint32_t)xTaskGetTickCount();
  const uint32_t idleNow = s_idleCount[0] + s_idleCount[1];
  static uint32_t lastTick = 0, lastIdle = 0;
  static bool haveLast = false;
  if (!haveLast) {
    lastTick = nowTick; lastIdle = idleNow; haveLast = true;
    return 0;
  }
  const uint32_t dTick = nowTick - lastTick;
  const uint32_t dIdle = idleNow - lastIdle;
  lastTick = nowTick; lastIdle = idleNow;
  if (dTick == 0) return 0;
  // 每秒 tick 数（CONFIG_FREERTOS_HZ，通常 1000），双核 → 分母 dTick*2。
  const uint32_t possibleIdle = dTick * 2;
  uint32_t idlePct = (uint32_t)((uint64_t)dIdle * 100 / possibleIdle);
  if (idlePct > 100) idlePct = 100;
  return (int)(100 - idlePct);
}

// 当前缓存值（由外部每秒刷新一次，避免界面重复采样打乱窗口）。
static uint8_t s_cached = 0;                         // 必须先于引用它的函数声明
inline int cached() { return s_cached; }
inline void setCached(int v) { s_cached = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v); }

} // namespace CpuMonitor
