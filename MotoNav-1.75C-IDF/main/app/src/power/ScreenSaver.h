#pragma once
// PLAN-066/T-089 Robot Face 闲时屏保（Screen Saver）。
// 单编译单元：由 MotoNav.ino 在 PageNavigation.h 之后包含（此时 pairOn/callOn/fxOn/dragging 等状态变量均已就位）。
// 复用 idlePowerOffTimer.since 作为“最后人为活动”信号（触摸/按键/来电/导航已维护），
// app 改表盘由 dialStyleSet -> screenSaverKick 补一处重置。
// 函数声明见 src/core/FunctionDeclarations.h（供 HomePage.h 内的 dialStyleSet 提前看到 kick）。

// ---- 参数 ----
// PLAN-075：闲时等待由 App 配置（ssIdleSec 档位，见 DeviceContext.h），抖动固定 0~30s。
// 默认 60s + 0~30s = 60~90s，与改造前一致。显示时长不配置，仍 10~30s 随机。
static inline uint32_t ssIdleBaseMs() { return ssIdleSec * 1000UL; }
static const uint32_t SS_IDLE_JITTER_MS = 30000;   // 抖动 0~30s
static uint32_t ssShowMinMs   = 10000;   // 显示下限 10s
static uint32_t ssShowJitter  = 20000;   // 抖动 0~20s → 显示 10~30s
static const uint32_t SS_FRAME_MS = 33;  // 30fps 限帧

static bool     screenSaverOn            = false;  // 主循环据此跳过常规绘制
static bool     screenSaverRedrawPending = false;  // 退出后强制重画一次原表盘
static uint32_t screenSaverStartSince    = 0;      // 进入时记录的 since（人为检测基准）
static uint32_t screenSaverUntil         = 0;      // 本次显示结束时刻
static uint32_t screenSaverNextIdleMs    = 0;      // 本轮闲时阈值（0=首轮待抽）
static uint32_t screenSaverLastExitAt    = 0;      // 上次屏保退出时刻（闲时基准，独立于关机计时）
static uint32_t ssDrawAt                 = 0;      // 限帧时间戳
static face_t   ssFace;                           // 屏保专用表情实例（不污染表盘 face）
static uint8_t  ssFb[FACE_FB_SIZE];               // 1024B 页格式帧缓冲（静态，无 PSRAM）

static uint32_t ssRand(uint32_t span) { return span ? esp_random() % (span + 1) : 0; }

// app 改表盘 / 改屏保配置 / 其它需要“算作人为”的入口调用：重置活动信号 + 立即退出屏保
void screenSaverKick() {
  idlePowerOffReset(&idlePowerOffTimer, millis());
  screenSaverOn = false;
  screenSaverNextIdleMs = 0;   // PLAN-075：清掉当前轮阈值，改档位后用新档位重抽（否则旧阈值要走完才生效）
}

// 每帧状态推进（放在主循环 idlePowerOffDue 之后、绘制之前）
void screenSaverStateTick(uint32_t now) {
  // PLAN-075：开关关闭时完全不触发；若关命令到达时正在显示，立即退出恢复原表盘。
  if (!ssEnabled) {
    if (screenSaverOn) {
      screenSaverOn = false;
      screenSaverLastExitAt = now;
      screenSaverRedrawPending = true;
    }
    return;
  }
  if (screenSaverOn) {
    const bool humanActed = idlePowerOffTimer.since != screenSaverStartSince;
    const bool timedOut   = (int32_t)(now - screenSaverUntil) >= 0;
    const bool condBroken = deviceControls.asleep || inNav || cruiseOn ||
        page != 0 || !onWaitScreen || sliding || dragging || touchDown ||
        pairOn || pairReq || callOn || fxOn || dialPickerActive || staleShown;
    if (humanActed || timedOut || condBroken) {
      screenSaverOn = false;
      screenSaverLastExitAt = now;                            // 闲时从"本次退出"重新起算
      screenSaverRedrawPending = true;                        // 下一帧强制重画原表盘
      screenSaverNextIdleMs = ssIdleBaseMs() + ssRand(SS_IDLE_JITTER_MS);  // 重抽下一轮
    }
    return;
  }
  // 待机：检查触发条件
  if (deviceControls.asleep || inNav || cruiseOn || page != 0 || !onWaitScreen ||
      sliding || dragging || touchDown || pairOn || pairReq || callOn || fxOn ||
      dialPickerActive || staleShown) return;
  if (screenSaverNextIdleMs == 0)
    screenSaverNextIdleMs = ssIdleBaseMs() + ssRand(SS_IDLE_JITTER_MS);
  // 取"最后人为活动"与"上次屏保退出"中较晚者，避免退出后立刻重触发
  const uint32_t idleBase = screenSaverLastExitAt > idlePowerOffTimer.since
                            ? screenSaverLastExitAt : idlePowerOffTimer.since;
  if ((uint32_t)(now - idleBase) < screenSaverNextIdleMs) return;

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
