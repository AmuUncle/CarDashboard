// PLAN-019: offline speech (WakeNet9 "ni hao xiao xin" + MultiNet7 Chinese) for figOS.
// core1 callback only xQueueSend()s a command id; core0's frame loop drains the queue (voice_step), runs the
// capsule state machine, and (phase 2) drives the business through OS-level APIs. Never write core0 globals from
// core1. On HOST and on the 16 MiB CrowPanel this whole module compiles to no-ops (no esp-sr in those builds).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#if defined(HOST) || defined(FIG_BOARD_CROWPANEL)
#define FIG_VOICE_DISABLED 1
#else
#define FIG_VOICE_DISABLED 0
#endif

#if !FIG_VOICE_DISABLED

#include "audio.h"
#include "esp_err.h"

void voiceInit(void);              // after audio init (needs the voice stream): builds the queue and starts the SR engine. PLAN-020 2c boots it BEFORE fig_bt_init so the model-load DMA peak doesn't stack on the BLE controller's resident block.
void voiceStep(float dt);          // core0 frame loop: drain queue, capsule timing, phase-2 business
void voiceDraw(void);              // overlay, after notifications, before the mic indicator
void voiceConsole(const char *a, const char *b);  // `voice` read-only diagnostics (Q6: no threshold control)
bool voiceReady(void);
bool voiceCapsuleShowing(void);    // the loop uses this to keep redrawing while the pill animates

// audio.c's internal voice-stream hooks are declared in audio.h (which this header includes above).

#else

static inline void voiceInit(void) {}
static inline void voiceStep(float dt) { (void)dt; }
static inline void voiceDraw(void) {}
static inline void voiceConsole(const char *a, const char *b) { (void)a; (void)b; }
static inline bool voiceReady(void) { return false; }
static inline bool voiceCapsuleShowing(void) { return false; }

#endif
