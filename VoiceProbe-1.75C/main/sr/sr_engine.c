#include "sr_engine.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "model_path.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "esp_wn_models.h"

#include "audio_hw.h"
#include "stats.h"
#include "voice_words.h"

static const char *TAG = "sr_engine";

#define FEED_TASK_STACK   4096
#define FETCH_TASK_STACK  6144
#define FEED_PRIO         5
#define FETCH_PRIO        5
#define SR_CORE           1

static const esp_afe_sr_iface_t *s_afe;
static esp_afe_sr_data_t       *s_afe_data;
static const esp_mn_iface_t    *s_mn;
static model_iface_data_t      *s_mn_data;
static srmodel_list_t          *s_models;

static TaskHandle_t s_feed_task;
static TaskHandle_t s_fetch_task;
static vp_sr_cb_t  s_cb;
static void       *s_cb_ctx;

static int   s_feed_chunksize;
static int   s_fetch_chunksize;
static int   s_channels;
static int   s_mn_chunksize;
static int16_t *s_feed_buf;
static int16_t *s_mn_buf;
static int   s_mn_cap;
static int   s_mn_len;

static volatile int s_listening;
static int64_t      s_window_start_us;
static int          s_cmd_window_ms;

static void emit(const vp_sr_evt_t *ev)
{
    if (ev->type == VP_SR_WAKE) {
        stats_report_event(VP_EV_WAKE, ev->latency_ms, ev->prob);
    } else if (ev->type == VP_SR_CMD) {
        stats_report_event(VP_EV_CMD, ev->latency_ms, ev->prob);
    } else {
        stats_report_event(VP_EV_TIMEOUT, ev->latency_ms, ev->prob);
    }
    if (s_cb) {
        s_cb(ev, s_cb_ctx);
    }
}

static void end_window(void)
{
    s_afe->enable_wakenet(s_afe_data);
    s_listening = 0;
    s_mn_len = 0;
}

static void on_wake(const afe_fetch_result_t *res)
{
    int64_t now = esp_timer_get_time();
    s_afe->disable_wakenet(s_afe_data);
    s_mn->clean(s_mn_data);
    s_mn_len = 0;
    s_listening = 1;
    s_window_start_us = now;

    vp_sr_evt_t ev = {
        .type = VP_SR_WAKE,
        .word_id = VP_ID_WAKE,
        .command_id = 0,
        .prob = 1.0f,
        .latency_ms = 0,
        .wake_word_index = res->wake_word_index,
        .wakenet_model_index = res->wakenet_model_index,
    };
    ESP_LOGI(TAG, "[WAKE] t_ms=%u wn_index=%d wn_model=%d volume=%.1fdB",
             (unsigned)(now / 1000), res->wake_word_index,
             res->wakenet_model_index, (double)res->data_volume);
    emit(&ev);
}

static void on_timeout(const char *reason)
{
    int latency = (int)((esp_timer_get_time() - s_window_start_us) / 1000);
    ESP_LOGI(TAG, "[TIMEOUT] t_ms=%u reason=%s latency_ms=%d",
             (unsigned)(esp_timer_get_time() / 1000), reason, latency);
    vp_sr_evt_t ev = {
        .type = VP_SR_TIMEOUT, .word_id = -1, .command_id = 0,
        .prob = 0.0f, .latency_ms = latency,
        .wake_word_index = 0, .wakenet_model_index = 0,
    };
    emit(&ev);
    end_window();
}

static void on_command(const esp_mn_results_t *r)
{
    int latency = (int)((esp_timer_get_time() - s_window_start_us) / 1000);
    for (int i = 0; i < r->num; i++) {
        int id = r->command_id[i];
        const vp_word_t *w = vp_word_by_id(id);
        float prob = r->prob[i];
        ESP_LOGI(TAG,
                 "[CMD] t_ms=%u id=%d text=%s cmd_id=%d prob=%.3f "
                 "latency_ms=%d string=\"%s\"",
                 (unsigned)(esp_timer_get_time() / 1000), id,
                 w ? w->display : "?", id, (double)prob, latency, r->string);
        vp_sr_evt_t ev = {
            .type = VP_SR_CMD,
            .word_id = id,
            .command_id = id,
            .prob = prob,
            .latency_ms = latency,
            .wake_word_index = 0,
            .wakenet_model_index = 0,
        };
        emit(&ev);
    }
}

/* Feed enhanced mono AFE output into MultiNet in chunksize-sized blocks. */
static void process_multinet(const int16_t *data, int samples)
{
    for (int i = 0; i < samples && s_mn_len < s_mn_cap; i++) {
        s_mn_buf[s_mn_len++] = data[i];
    }

    while (s_mn_len >= s_mn_chunksize) {
        int64_t t0 = esp_timer_get_time();
        esp_mn_state_t st = s_mn->detect(s_mn_data, s_mn_buf);
        stats_report_mn_frame((uint32_t)(esp_timer_get_time() - t0));

        if (st == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *r = s_mn->get_results(s_mn_data);
            on_command(r);
            s_mn->clean(s_mn_data);
            end_window();
            return;
        }
        if (st == ESP_MN_STATE_TIMEOUT) {
            s_mn->clean(s_mn_data);
            on_timeout("multinet");
            return;
        }

        s_mn_len -= s_mn_chunksize;
        if (s_mn_len > 0) {
            memmove(s_mn_buf, s_mn_buf + s_mn_chunksize,
                    (size_t)s_mn_len * sizeof(int16_t));
        }
    }
}

static void feed_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "feed task up: %d samples x %d ch @ core %d",
             s_feed_chunksize, s_channels, SR_CORE);
    while (1) {
        if (audio_hw_read(s_feed_buf, s_feed_chunksize) == ESP_OK) {
            s_afe->feed(s_afe_data, s_feed_buf);
        } else {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
}

static void fetch_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "fetch task up: %d samples/frame, mn chunk=%d @ core %d",
             s_fetch_chunksize, s_mn_chunksize, SR_CORE);
    while (1) {
        afe_fetch_result_t *res = s_afe->fetch(s_afe_data);
        if (res == NULL || res->ret_value < 0) {
            continue;
        }
        int64_t t0 = esp_timer_get_time();

        if (res->wakeup_state == WAKENET_DETECTED) {
            on_wake(res);
            stats_report_afe_frame((uint32_t)(esp_timer_get_time() - t0));
            /* Wake-word audio belongs to the wake word, not to a command:
             * skip this frame so MultiNet starts on clean speech. */
            continue;
        }

        if (s_listening) {
            process_multinet(res->data, res->data_size / (int)sizeof(int16_t));
        }

        if (s_listening &&
            (esp_timer_get_time() - s_window_start_us) > (int64_t)s_cmd_window_ms * 1000) {
            s_mn->clean(s_mn_data);
            on_timeout("window");
        }

        stats_report_afe_frame((uint32_t)(esp_timer_get_time() - t0));
    }
}

static esp_err_t register_commands(void)
{
    esp_mn_commands_alloc(s_mn, s_mn_data);
    esp_mn_commands_clear();

    for (int id = 1; id < VP_WORD_COUNT; id++) {
        const char *p = g_vp_words[id].pinyin;
        if (p == NULL || p[0] == '\0') {
            continue;
        }
        char tmp[128];
        strncpy(tmp, p, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = '\0';
        char *save = NULL;
        char *tok = strtok_r(tmp, ";", &save);
        while (tok != NULL) {
            esp_err_t e = esp_mn_commands_add(id, tok);
            if (e != ESP_OK) {
                ESP_LOGE(TAG, "invalid pinyin for id=%d: \"%s\"", id, tok);
            } else {
                ESP_LOGI(TAG, "command id=%d pinyin=\"%s\" -> %s",
                         id, tok, g_vp_words[id].display);
            }
            tok = strtok_r(NULL, ";", &save);
        }
    }

    esp_mn_error_t *err = esp_mn_commands_update();
    if (err != NULL) {
        ESP_LOGE(TAG, "esp_mn_commands_update() rejected %d phrase(s):",
                 err->num);
        for (int i = 0; i < err->num; i++) {
            ESP_LOGE(TAG, "  invalid: \"%s\"",
                     err->phrases[i]->string ? err->phrases[i]->string : "?");
        }
        return ESP_FAIL;
    }
    esp_mn_active_commands_print();
    return ESP_OK;
}

esp_err_t sr_engine_init(vp_sr_cb_t cb, void *ctx)
{
    s_cb = cb;
    s_cb_ctx = ctx;
    s_cmd_window_ms = CONFIG_VP_CMD_WINDOW_MS;

    /* 1. Models from the "model" partition (packed by esp-sr's CMake). */
    s_models = esp_srmodel_init("model");
    if (s_models == NULL || s_models->num <= 0) {
        ESP_LOGE(TAG, "esp_srmodel_init(\"model\") found no models. "
                      "Did you run `idf.py flash` (not app-flash)?");
        return ESP_FAIL;
    }
    for (int i = 0; i < s_models->num; i++) {
        ESP_LOGI(TAG, "model[%d]: %s", i, s_models->model_name[i]);
    }

    /* 2. AFE (AFE_TYPE_SR runs WakeNet internally). */
    const char *fmt = CONFIG_VP_AFE_INPUT_FORMAT;
    afe_mode_t mode = CONFIG_VP_AFE_HIGH_PERF ? AFE_MODE_HIGH_PERF
                                              : AFE_MODE_LOW_COST;
    afe_config_t *cfg = afe_config_init(fmt, s_models, AFE_TYPE_SR, mode);
    if (cfg == NULL) {
        ESP_LOGE(TAG, "afe_config_init(\"%s\") failed", fmt);
        return ESP_FAIL;
    }
    cfg->wakenet_init = true;
    cfg->wakenet_model_name = esp_srmodel_filter(s_models, ESP_WN_PREFIX, NULL);
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    cfg->afe_perferred_core = SR_CORE;
    if (cfg->wakenet_model_name != NULL) {
        ESP_LOGI(TAG, "wakenet model: %s", cfg->wakenet_model_name);
    } else {
        ESP_LOGE(TAG, "no WakeNet model packed (check CONFIG_SR_WN_*)");
        afe_config_free(cfg);
        return ESP_FAIL;
    }

    s_afe = esp_afe_handle_from_config(cfg);
    if (s_afe != NULL) {
        s_afe_data = s_afe->create_from_config(cfg);
    }
    afe_config_free(cfg);
    if (s_afe == NULL || s_afe_data == NULL) {
        ESP_LOGE(TAG, "AFE create failed");
        return ESP_FAIL;
    }
    s_afe->print_pipeline(s_afe_data);

    s_feed_chunksize  = s_afe->get_feed_chunksize(s_afe_data);
    s_fetch_chunksize = s_afe->get_fetch_chunksize(s_afe_data);
    s_channels        = s_afe->get_feed_channel_num(s_afe_data);
    ESP_LOGI(TAG, "AFE: feed=%d x %d ch, fetch=%d, rate=%d Hz",
             s_feed_chunksize, s_channels, s_fetch_chunksize,
             s_afe->get_samp_rate(s_afe_data));
    if (s_channels != audio_hw_channels()) {
        ESP_LOGE(TAG, "AFE wants %d channels but audio_hw is configured for %d; "
                      "make VP_AFE_INPUT_FORMAT length match the I2S channel count",
                 s_channels, audio_hw_channels());
        return ESP_FAIL;
    }

    /* 3. MultiNet7 Chinese command word model. */
    char *mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_CHINESE);
    if (mn_name == NULL) {
        ESP_LOGW(TAG, "cn multinet not found, trying any multinet model");
        mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, NULL);
    }
    if (mn_name == NULL) {
        ESP_LOGE(TAG, "no MultiNet model packed (check CONFIG_SR_MN_CN_*)");
        return ESP_FAIL;
    }
    s_mn = esp_mn_handle_from_name(mn_name);
    if (s_mn == NULL) {
        ESP_LOGE(TAG, "esp_mn_handle_from_name(%s) failed", mn_name);
        return ESP_FAIL;
    }
    s_mn_data = s_mn->create(mn_name, s_cmd_window_ms);
    if (s_mn_data == NULL) {
        ESP_LOGE(TAG, "MultiNet create failed");
        return ESP_FAIL;
    }
    s_mn->set_det_threshold(s_mn_data,
                            (float)CONFIG_VP_MN_THRESHOLD / 100.0f);
    s_mn_chunksize = s_mn->get_samp_chunksize(s_mn_data);
    ESP_LOGI(TAG, "MultiNet %s: %d Hz, chunk=%d samples, threshold=%.2f",
             mn_name, s_mn->get_samp_rate(s_mn_data), s_mn_chunksize,
             (double)((float)CONFIG_VP_MN_THRESHOLD / 100.0f));

    if (register_commands() != ESP_OK) {
        return ESP_FAIL;
    }

    /* 4. Buffers. Feed buffer stays in internal RAM for AFE throughput. */
    s_feed_buf = (int16_t *)heap_caps_malloc(
        (size_t)s_feed_chunksize * s_channels * sizeof(int16_t),
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_mn_cap = s_mn_chunksize * 8 + s_fetch_chunksize;
    s_mn_buf = (int16_t *)heap_caps_malloc(
        (size_t)s_mn_cap * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (s_feed_buf == NULL || s_mn_buf == NULL) {
        ESP_LOGE(TAG, "audio buffer allocation failed (feed=%d mn=%d)",
                 s_feed_chunksize * s_channels, s_mn_cap);
        return ESP_ERR_NO_MEM;
    }

    /* 5. Both tasks pinned to core 1; UI / stats stay on core 0. */
    xTaskCreatePinnedToCore(feed_task, "vp_feed", FEED_TASK_STACK, NULL,
                            FEED_PRIO, &s_feed_task, SR_CORE);
    xTaskCreatePinnedToCore(fetch_task, "vp_fetch", FETCH_TASK_STACK, NULL,
                            FETCH_PRIO, &s_fetch_task, SR_CORE);
    stats_set_sr_tasks(s_feed_task, s_fetch_task);

    ESP_LOGI(TAG, "SR engine ready. Wake word: %s | command window: %d ms",
             g_vp_words[VP_ID_WAKE].display, s_cmd_window_ms);
    return ESP_OK;
}

void sr_engine_get_tasks(TaskHandle_t *feed, TaskHandle_t *fetch)
{
    if (feed)  *feed = s_feed_task;
    if (fetch) *fetch = s_fetch_task;
}
