#pragma once

#include "stats.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VP_UI_IDLE = 0,      /* WakeNet listening for the wake word */
    VP_UI_LISTENING,      /* Command window open, MultiNet running */
    VP_UI_WAKE,           /* Wake word just detected */
} vp_ui_state_t;

/** Starts the BSP display + LVGL and builds the round-screen UI. */
void ui_init(void);

void ui_set_state(vp_ui_state_t st);

/** Show a recognised word, its probability and wake->hit latency. */
void ui_show_word(int word_id, float prob, int latency_ms);

/** Command window expired without a hit. */
void ui_show_timeout(void);

/** Refresh the three resource-monitor rows (called at 1 Hz). */
void ui_set_stats(const vp_stat_t *s);

#ifdef __cplusplus
}
#endif
