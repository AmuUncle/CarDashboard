#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { VP_SR_WAKE = 0, VP_SR_CMD, VP_SR_TIMEOUT } vp_sr_event_t;
typedef struct {
    vp_sr_event_t type;
    int word_id;
    int command_id;
    float prob;
    int latency_ms;
    int wake_word_index;
    int wakenet_model_index;
} vp_sr_evt_t;
typedef void (*vp_sr_cb_t)(const vp_sr_evt_t *ev, void *ctx);
inline int sr_engine_init(vp_sr_cb_t, void *) { return 0; }
inline void sr_engine_set_wake_threshold(float) {}
inline void sr_engine_set_cmd_threshold(int) {}
inline void sr_engine_get_thresholds(float *w, int *c) { *w = 0; *c = 0; }
#define CONFIG_VP_AFE_INPUT_FORMAT "1"
#ifdef __cplusplus
}
#endif
