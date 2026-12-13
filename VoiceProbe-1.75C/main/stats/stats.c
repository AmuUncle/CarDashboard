#include "stats.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "stats";

#define STAT_TASK_STACK   4096
#define RUNTIME_BUF_SIZE   3072

static vp_stat_t   s_stat;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* Per-period accumulators (reset every period). */
static uint64_t s_afe_sum;
static uint32_t s_afe_max;
static uint32_t s_afe_cnt;
static uint64_t s_mn_sum;
static uint32_t s_mn_max;
static uint32_t s_mn_cnt;
static uint32_t s_refr_cnt;
static uint32_t s_frame_cnt;

static TaskHandle_t s_feed_task;
static TaskHandle_t s_fetch_task;
static TaskHandle_t s_stat_task;

void stats_report_afe_frame(uint32_t us)
{
    taskENTER_CRITICAL(&s_lock);
    s_afe_sum += us;
    s_afe_cnt++;
    s_frame_cnt++;
    if (us > s_afe_max) s_afe_max = us;
    taskEXIT_CRITICAL(&s_lock);
}

void stats_report_mn_frame(uint32_t us)
{
    taskENTER_CRITICAL(&s_lock);
    s_mn_sum += us;
    s_mn_cnt++;
    if (us > s_mn_max) s_mn_max = us;
    taskEXIT_CRITICAL(&s_lock);
}

void stats_report_refr(void)
{
    taskENTER_CRITICAL(&s_lock);
    s_refr_cnt++;
    taskEXIT_CRITICAL(&s_lock);
}

void stats_report_event(vp_event_type_t type, int latency_ms, float prob)
{
    taskENTER_CRITICAL(&s_lock);
    if (type == VP_EV_WAKE)        s_stat.wake_count++;
    else if (type == VP_EV_CMD)    s_stat.cmd_count++;
    else if (type == VP_EV_TIMEOUT) s_stat.timeout_count++;
    s_stat.last_latency_ms = latency_ms;
    s_stat.last_prob = prob;
    taskEXIT_CRITICAL(&s_lock);
}

void stats_set_sr_tasks(TaskHandle_t feed, TaskHandle_t fetch)
{
    s_feed_task = feed;
    s_fetch_task = fetch;
}

void stats_get(vp_stat_t *out)
{
    taskENTER_CRITICAL(&s_lock);
    *out = s_stat;
    taskEXIT_CRITICAL(&s_lock);
}

void stats_print_csv_header(void)
{
    ESP_LOGI(TAG, "[STAT] t_ms,heap_int,heap_psram,min_ever,largest_int,"
                   "largest_psram,cpu_pct,afe_us_avg,afe_us_max,mn_us_avg,"
                   "mn_us_max,frames,fps,wake,cmd,timeout,lat_ms,prob,"
                   "feed_hw,fetch_hw,stat_hw");
}

/* vTaskGetRunTimeStats() prints "Task AbsTime %Time". Sum AbsTime over all
 * tasks and subtract IDLE to derive total CPU load. */
static float read_cpu_usage(char *buf, size_t len)
{
    vTaskGetRunTimeStats(buf);
    uint64_t total = 0, idle = 0;
    char *save = NULL;
    char *line = strtok_r(buf, "\n", &save);
    while (line != NULL) {
        char name[40];
        unsigned long abs_time = 0;
        unsigned pct = 0;
        if (sscanf(line, "%39s %lu %u%%", name, &abs_time, &pct) >= 2) {
            total += abs_time;
            if (strncmp(name, "IDLE", 4) == 0) {
                idle += abs_time;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    (void)len;
    if (total == 0) {
        return 0.0f;
    }
    return 100.0f * (float)(total - idle) / (float)total;
}

static void stats_task(void *arg)
{
    char *runtime_buf = (char *)heap_caps_malloc(RUNTIME_BUF_SIZE, MALLOC_CAP_8BIT);
    if (runtime_buf == NULL) {
        ESP_LOGE(TAG, "runtime stats buffer alloc failed");
        vTaskDelete(NULL);
        return;
    }

    const uint32_t period_ms = CONFIG_VP_STAT_PERIOD_MS;
    TickType_t last = xTaskGetTickCount();
    uint32_t last_t = (uint32_t)(esp_timer_get_time() / 1000);

    while (1) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(period_ms));
        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        uint32_t elapsed_ms = now - last_t;
        if (elapsed_ms == 0) elapsed_ms = period_ms;
        last_t = now;

        uint64_t afe_sum, mn_sum, refr, frames;
        uint32_t afe_max, afe_cnt, mn_max, mn_cnt;
        taskENTER_CRITICAL(&s_lock);
        afe_sum = s_afe_sum;   afe_max = s_afe_max;   afe_cnt = s_afe_cnt;
        mn_sum  = s_mn_sum;    mn_max  = s_mn_max;    mn_cnt  = s_mn_cnt;
        refr    = s_refr_cnt;  frames  = s_frame_cnt;
        s_afe_sum = 0; s_afe_max = 0; s_afe_cnt = 0;
        s_mn_sum  = 0; s_mn_max  = 0; s_mn_cnt  = 0;
        s_refr_cnt = 0; s_frame_cnt = 0;

        s_stat.heap_int       = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        s_stat.heap_psram     = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        s_stat.min_ever       = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
        s_stat.largest_int    = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
        s_stat.largest_psram  = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        s_stat.afe_us_avg     = afe_cnt ? (uint32_t)(afe_sum / afe_cnt) : 0;
        s_stat.afe_us_max     = afe_max;
        s_stat.mn_us_avg      = mn_cnt ? (uint32_t)(mn_sum / mn_cnt) : 0;
        s_stat.mn_us_max      = mn_max;
        s_stat.frame_count    = (uint32_t)frames;
        s_stat.fps            = (uint32_t)(refr * 1000 / elapsed_ms);
        s_stat.feed_stack_hw  = s_feed_task  ? (uint32_t)uxTaskGetStackHighWaterMark(s_feed_task) : 0;
        s_stat.fetch_stack_hw = s_fetch_task ? (uint32_t)uxTaskGetStackHighWaterMark(s_fetch_task) : 0;
        s_stat.stat_stack_hw  = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        taskEXIT_CRITICAL(&s_lock);

        runtime_buf[0] = '\0';
        float cpu = read_cpu_usage(runtime_buf, RUNTIME_BUF_SIZE);
        taskENTER_CRITICAL(&s_lock);
        s_stat.cpu_pct = cpu;
        vp_stat_t snap = s_stat;
        taskEXIT_CRITICAL(&s_lock);

        ESP_LOGI(TAG,
                 "[STAT] %u,%u,%u,%u,%u,%u,%.1f,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d,%.3f,%u,%u,%u",
                 (unsigned)now,
                 (unsigned)snap.heap_int, (unsigned)snap.heap_psram,
                 (unsigned)snap.min_ever, (unsigned)snap.largest_int,
                 (unsigned)snap.largest_psram, (double)snap.cpu_pct,
                 (unsigned)snap.afe_us_avg, (unsigned)snap.afe_us_max,
                 (unsigned)snap.mn_us_avg, (unsigned)snap.mn_us_max,
                 (unsigned)snap.frame_count, (unsigned)snap.fps,
                 (unsigned)snap.wake_count, (unsigned)snap.cmd_count,
                 (unsigned)snap.timeout_count,
                 snap.last_latency_ms, (double)snap.last_prob,
                 (unsigned)snap.feed_stack_hw, (unsigned)snap.fetch_stack_hw,
                 (unsigned)snap.stat_stack_hw);

        ui_set_stats(&snap);
    }
}

void stats_init(void)
{
    memset(&s_stat, 0, sizeof(s_stat));
    stats_print_csv_header();
    xTaskCreatePinnedToCore(stats_task, "vp_stats", STAT_TASK_STACK,
                            NULL, 3, &s_stat_task, 0);
}
