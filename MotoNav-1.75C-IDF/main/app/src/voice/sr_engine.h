#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VP_SR_WAKE = 0,
    VP_SR_CMD,
    VP_SR_TIMEOUT,
} vp_sr_event_t;

typedef struct {
    vp_sr_event_t type;
    int  word_id;          /* index into g_vp_words, 0 = wake word */
    int  command_id;       /* raw MultiNet command_id (0 for wake/timeout) */
    float prob;            /* MultiNet confidence */
    int  latency_ms;       /* window start -> hit, or wake detection latency */
    int  wake_word_index;  /* AFE wake_word_index */
    int  wakenet_model_index;
} vp_sr_evt_t;

typedef void (*vp_sr_cb_t)(const vp_sr_evt_t *ev, void *ctx);

/** Initialise esp-sr models, AFE, MultiNet word list and feed/fetch tasks. */
esp_err_t sr_engine_init(vp_sr_cb_t cb, void *ctx);

void sr_engine_get_tasks(TaskHandle_t *feed, TaskHandle_t *fetch);

/* T-123: $VOICE 诊断快照。core1 任务写计数、core0 console 读，字段为近似值。 */
typedef struct {
    int      init_done;     /* sr_engine_init 走到 stage=7 才置 1 */
    int      feed_alive;    /* feed 任务句柄非空且未删除 */
    int      fetch_alive;   /* fetch 任务句柄非空且未删除 */
    uint32_t feed_frames;   /* feed 成功送进 AFE 的帧数 */
    uint32_t fetch_frames;  /* fetch 拿到有效 AFE 结果的帧数 */
    uint32_t wake_cnt;      /* 累计唤醒次数 */
    uint32_t cmd_cnt;       /* 累计命令命中次数 */
    uint32_t timeout_cnt;   /* 累计命令窗口超时次数 */
    int      listening;     /* 当前是否处于命令窗口 */
    int      channels;      /* AFE 输入通道数 */
    int      feed_chunk;
    int      fetch_chunk;
    int      mn_chunk;
} vp_sr_status_t;

void sr_engine_get_status(vp_sr_status_t *out);

/* T-125: 运行时灵敏度调节（调用底层 AFE/MN 的运行时 API，无需重编译）。
 * 改动仅存在于 RAM，断电/重启后恢复 sdkconfig 默认值。
 * 返回 ESP_OK=成功，其它=失败（引擎未就绪 / 底层拒绝）。 */
int  sr_engine_set_wake_threshold(float threshold); /* 唤醒词阈值 0.40~0.9999，越小越灵敏 */
int  sr_engine_set_cmd_threshold(int percent);      /* 命令阈值百分数 1~99，越小越灵敏 */
int  sr_engine_reset_thresholds(void);              /* 恢复 wake=模型默认、cmd=CONFIG_VP_MN_THRESHOLD */
void sr_engine_get_thresholds(float *wake_threshold, int *cmd_percent);
                                                    /* wake_threshold<0 表示仍是模型默认 */

#ifdef __cplusplus
}
#endif
