#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VP_EV_WAKE = 0,
    VP_EV_CMD,
    VP_EV_TIMEOUT,
} vp_event_type_t;

typedef struct {
    uint32_t heap_int;         /* free internal RAM (bytes) */
    uint32_t heap_psram;       /* free PSRAM (bytes) */
    uint32_t min_ever;        /* lowest internal free ever (bytes) */
    uint32_t largest_int;     /* largest free block, internal */
    uint32_t largest_psram;   /* largest free block, PSRAM */
    float    cpu_pct;         /* 100 - IDLE% */
    uint32_t afe_us_avg;       /* AFE fetch frame cost */
    uint32_t afe_us_max;
    uint32_t mn_us_avg;        /* MultiNet detect() cost */
    uint32_t mn_us_max;
    uint32_t frame_count;      /* AFE frames processed in last period */
    uint32_t fps;             /* LVGL refresh rate */
    uint32_t wake_count;
    uint32_t cmd_count;
    uint32_t timeout_count;
    int      last_latency_ms;
    float    last_prob;
    uint32_t feed_stack_hw;    /* stack high water marks (words) */
    uint32_t fetch_stack_hw;
    uint32_t stat_stack_hw;
} vp_stat_t;

void stats_init(void);
void stats_set_sr_tasks(TaskHandle_t feed, TaskHandle_t fetch);

/** Called by sr_engine for every AFE fetch / MultiNet detect frame. */
void stats_report_afe_frame(uint32_t us);
void stats_report_mn_frame(uint32_t us);

/** Called on LV_EVENT_REFR_READY to measure display FPS. */
void stats_report_refr(void);

/** Called on wake / command / timeout events. */
void stats_report_event(vp_event_type_t type, int latency_ms, float prob);

void stats_get(vp_stat_t *out);
void stats_print_csv_header(void);

#ifdef __cplusplus
}
#endif
