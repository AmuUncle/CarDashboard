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

#ifdef __cplusplus
}
#endif
