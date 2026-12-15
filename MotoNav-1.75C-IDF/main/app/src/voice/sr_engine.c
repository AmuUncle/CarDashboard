#include "sr_engine.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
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
#include "voice_words.h"
/* PLAN-077: VoiceProbe 的 stats.h 统计模块不搬；帧耗时只保留 [PERF] 日志。 */
#define stats_report_mn_frame(us) ESP_LOGD(TAG, "[PERF] mn_us=%u", (unsigned)(us))
#define stats_report_afe_frame(us) ESP_LOGD(TAG, "[PERF] afe_us=%u", (unsigned)(us))
#define stats_set_sr_tasks(f, t) ((void)0)

static const char *TAG = "sr_engine";

/* T-105 临时诊断：ROM 直写串口，绕过 esp_log 过滤/缓冲，重启前一定能刷出。
 * 定位完成后必须全局搜索 "[SRINIT]" 删除（项目铁律：临时诊断代码不留）。 */
#define SR_DIAG(...) esp_rom_printf("[SRINIT] " __VA_ARGS__)

/* PLAN-078-diag-A：跳过 mn->create 以及后续所有需要 s_mn_data 的步骤，
 * 仅验证“卡死是不是 mn->create 本身引起”。=1 时 sr_engine_init 会提前
 * 返回 ESP_OK，不创建 AFE / feed / fetch，不注册命令；日志会打
 * "stage=3.2 SKIPPED (A)"。验证完确认 =0 恢复。 */
#ifndef PLAN078_SKIP_MN_CREATE
#define PLAN078_SKIP_MN_CREATE 0
#endif

/* PLAN-078-diag-B：把 s_mn->create() 搬到 core 1 上临时任务里跑，
 * core 0 主任务只用 semaphore 等。日志会出现 [mnworker] start/done。
 * =1 且 =0 (A 不跳) 时生效；验证完删除。 */
#ifndef PLAN078_MN_ON_CORE1
#define PLAN078_MN_ON_CORE1 0
#endif
#ifndef PLAN078_MN_WORKER_TIMEOUT_MS
#define PLAN078_MN_WORKER_TIMEOUT_MS 10000
#endif

/* T-122：feed/fetch 是常驻实时任务，栈放到 PSRAM，把 internal RAM 峰值让给
 * BLE controller / 显示 DMA。二者从不删除，故无需 vTaskDeleteWithCaps 配对。
 * 栈深单位是 StackType_t(4B)，数值保持不变即可。 */
#define FEED_TASK_STACK   4096
#define FETCH_TASK_STACK  6144
#define FEED_PRIO         5
#define FETCH_PRIO        5
#define SR_CORE           1

/* PLAN-078-diag: 定位 sr_engine_init 启动崩溃的精简日志。
 * 每次进入 esp-sr / FreeRTOS 外部 API 前后各一条，附内部 RAM / PSRAM
 * 空闲与最大连续块，方便复盘到底停在 AFE create、MN create 还是 malloc。
 * 定位结束后可以整块删掉。
 * T-105 修正：改用 ROM 直写（esp_rom_printf），因为实测本固件 app 阶段的
 * ESP_LOGI 全部不显示（只有项目 Serial.printf 的 [I][xxx] 可见），
 * 用 ESP_LOGI 打点等于没打。ROM 直写同步输出，重启前一定刷出。 */
#define LOG_STAGE(fmt, ...) SR_DIAG("[INIT] " fmt "\r\n", ##__VA_ARGS__)

static void log_heap(const char *point)
{
    size_t i_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t i_larg = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t p_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t p_larg = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    SR_DIAG("[INIT][mem] %s int=%u/%u psram=%u/%u\r\n",
            point,
            (unsigned)i_free, (unsigned)i_larg,
            (unsigned)p_free, (unsigned)p_larg);
}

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

/* T-125: 运行时阈值的当前值缓存。初值来自 sdkconfig，动态修改只写 RAM，不落盘。 */
static float s_wake_threshold = 0.0f;   /* 0 = 未动态改过，用模型默认（见 $VPSET 显示） */
static int   s_cmd_threshold  = CONFIG_VP_MN_THRESHOLD;

/* T-123: $VOICE 诊断计数。core1 写、core0 读，只读近似值，用 volatile 即可。 */
static volatile int      s_init_done;
static volatile uint32_t s_feed_frames;
static volatile uint32_t s_fetch_frames;
static volatile uint32_t s_wake_cnt;
static volatile uint32_t s_cmd_cnt;
static volatile uint32_t s_timeout_cnt;

static void emit(const vp_sr_evt_t *ev)
{
    /* PLAN-077: 只回调，不做 VoiceProbe 的统计上报（stats 模块不搬） */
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
    s_wake_cnt++;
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
    s_timeout_cnt++;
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
    s_cmd_cnt++;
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
            s_feed_frames++;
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
        s_fetch_frames++;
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
    LOG_STAGE("stage=4.0 mn_commands_alloc pre");
    esp_mn_commands_alloc(s_mn, s_mn_data);
    LOG_STAGE("stage=4.0 mn_commands_alloc post -> clear");
    esp_mn_commands_clear();
    LOG_STAGE("stage=4.1 mn_commands_add begin, VP_WORD_COUNT=%d", VP_WORD_COUNT);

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

    LOG_STAGE("stage=4.2 mn_commands_update pre");
    log_heap("before mn_commands_update");
    esp_mn_error_t *err = esp_mn_commands_update();
    LOG_STAGE("stage=4.2 mn_commands_update -> %s",
              err == NULL ? "OK" : "REJECTED");
    log_heap("after mn_commands_update");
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

/* PLAN-078-diag: 心跳任务，只用来判定 mn->create 挂死时 CPU 是否还在跑。
 * 若 sr_engine_init 里死循环前 UART 沉默，但 HB 还在打 → 只有 loopTask 卡住；
 * HB 也停 → 整颗 CPU 冻住（cache 关 / PSRAM 总线死锁）。
 * 定位结束必须删除。 */
static TaskHandle_t s_hb_task = NULL;
static void hb_task(void *arg)
{
    (void)arg;
    unsigned n = 0;
    while (1) {
        SR_DIAG("[SRINIT][HB] n=%u t=%lld ms\r\n", n, (long long)(esp_timer_get_time() / 1000));
        n++;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

static void hb_stop(void)
{
    if (s_hb_task != NULL) {
        SR_DIAG("[SRINIT][HB] stop\r\n");
        vTaskDelete(s_hb_task);
        s_hb_task = NULL;
    }
}

#if PLAN078_MN_ON_CORE1
/* PLAN-078-diag-B: mn->create worker，钉在 core 1 上，避免 core 0 主任务上下文的影响。 */
struct mn_create_job {
    const char         *model_name;
    int                 timeout_ms;
    model_iface_data_t *result;
    SemaphoreHandle_t   done;
};
static void mn_create_worker(void *arg)
{
    struct mn_create_job *job = (struct mn_create_job *)arg;
    SR_DIAG("[SRINIT][mnworker] start core=%d model=%s\r\n",
            (int)xPortGetCoreID(), job->model_name ? job->model_name : "?");
    log_heap("mnworker before create");
    job->result = s_mn->create(job->model_name, job->timeout_ms);
    SR_DIAG("[SRINIT][mnworker] done result=%p\r\n", (void *)job->result);
    log_heap("mnworker after create");
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}
#endif

esp_err_t sr_engine_init(vp_sr_cb_t cb, void *ctx)
{
    LOG_STAGE("enter");
    log_heap("enter");
    /* PLAN-078-diag: 心跳放 core 0（sr_engine 相关任务全部在 core 1），栈 1.5 KB 就够。 */
    xTaskCreatePinnedToCore(hb_task, "vp_hb", 1536, NULL, 1, &s_hb_task, 0);
    s_cb = cb;
    s_cb_ctx = ctx;
    s_cmd_window_ms = CONFIG_VP_CMD_WINDOW_MS;

    /* 1. Models from the "model" partition (packed by esp-sr's CMake). */
    LOG_STAGE("stage=1.0 esp_srmodel_init pre");
    s_models = esp_srmodel_init("model");
    LOG_STAGE("stage=1.0 esp_srmodel_init -> %p num=%d",
              (void *)s_models, s_models ? s_models->num : -1);
    log_heap("after esp_srmodel_init");
    if (s_models == NULL || s_models->num <= 0) {
        ESP_LOGE(TAG, "esp_srmodel_init(\"model\") found no models. "
                      "Did you run `idf.py flash` (not app-flash)?");
        return ESP_FAIL;
    }
    for (int i = 0; i < s_models->num; i++) {
        ESP_LOGI(TAG, "model[%d]: %s", i, s_models->model_name[i]);
    }

    /* PLAN-080: MultiNet create + command registration moved BEFORE AFE.
     * MN only needs s_models + cmd window; AFE (below) allocates mostly from
     * PSRAM and tolerates the smaller internal heap after MN. Building MN
     * first uses the freshest internal RAM (largest contiguous block ~23 KB
     * on entry vs ~7 KB right after AFE create). */

    /* 3. MultiNet7 Chinese command word model. */
    LOG_STAGE("stage=3.0 esp_srmodel_filter(mn) pre");
    char *mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_CHINESE);
    if (mn_name == NULL) {
        ESP_LOGW(TAG, "cn multinet not found, trying any multinet model");
        mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, NULL);
    }
    if (mn_name == NULL) {
        ESP_LOGE(TAG, "no MultiNet model packed (check CONFIG_SR_MN_CN_*)");
        return ESP_FAIL;
    }
    LOG_STAGE("stage=3.0 esp_srmodel_filter(mn) -> %s", mn_name);
    s_mn = esp_mn_handle_from_name(mn_name);
    LOG_STAGE("stage=3.1 esp_mn_handle_from_name -> %p", (void *)s_mn);
    if (s_mn == NULL) {
        ESP_LOGE(TAG, "esp_mn_handle_from_name(%s) failed", mn_name);
        return ESP_FAIL;
    }
    LOG_STAGE("stage=3.2 mn->create pre (timeout=%d ms)", s_cmd_window_ms);
    log_heap("before mn create (EARLY, before AFE)");
#if PLAN078_SKIP_MN_CREATE
    LOG_STAGE("stage=3.2 SKIPPED (PLAN-078-diag-A): mn->create not called");
    log_heap("end of sr_engine_init (A: skipped)");
    hb_stop();
    return ESP_OK;
#elif PLAN078_MN_ON_CORE1
    /* PLAN-078-diag-B: 把 create 丢到 core 1 上的临时任务里，主任务等 semaphore。 */
    {
        struct mn_create_job *job = (struct mn_create_job *)calloc(1, sizeof(*job));
        job->model_name = mn_name;
        job->timeout_ms = s_cmd_window_ms;
        job->done = xSemaphoreCreateBinary();
        LOG_STAGE("stage=3.2 dispatch mn worker to core %d", SR_CORE);
        BaseType_t ok = xTaskCreatePinnedToCore(mn_create_worker, "mn_init", 8192,
                                                job, 6, NULL, SR_CORE);
        LOG_STAGE("stage=3.2 worker create rc=%d", (int)ok);
        if (ok != pdPASS) {
            vSemaphoreDelete(job->done);
            free(job);
            return ESP_FAIL;
        }
        BaseType_t got = xSemaphoreTake(job->done,
                                        pdMS_TO_TICKS(PLAN078_MN_WORKER_TIMEOUT_MS));
        SR_DIAG("[SRINIT] mn worker wait=%s\r\n",
                got == pdTRUE ? "OK" : "TIMEOUT");
        if (got == pdTRUE) {
            s_mn_data = job->result;
            vSemaphoreDelete(job->done);
            free(job);
        } else {
            /* 不删 worker / 不 free job：worker 还在 core 1 上跑，
             * 它完成后会自己写 job->result 并 give semaphore。
             * 此时故意在 core 0 上轮询，方便观察 HB 是否恢复。 */
            SR_DIAG("[SRINIT] mn worker TIMEOUT, spin on core 0 to observe HB\r\n");
            for (int i = 0; i < 5; i++) {
                SR_DIAG("[SRINIT][spin] i=%d t=%lld ms\r\n",
                        i, (long long)(esp_timer_get_time() / 1000));
                vTaskDelay(pdMS_TO_TICKS(1000));
            }
            SR_DIAG("[SRINIT][spin] result=%p\r\n", (void *)job->result);
            s_mn_data = job->result;
            /* job / done 泄漏：诊断代码，重启就清。 */
        }
    }
    LOG_STAGE("stage=3.2 mn->create -> %p", (void *)s_mn_data);
    log_heap("after mn create");
#else
    s_mn_data = s_mn->create(mn_name, s_cmd_window_ms);
    LOG_STAGE("stage=3.2 mn->create -> %p", (void *)s_mn_data);
    log_heap("after mn create");
#endif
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

    /* 2. AFE (AFE_TYPE_SR runs WakeNet internally). */
    LOG_STAGE("stage=2.0 afe_config_init pre");
    const char *fmt = CONFIG_VP_AFE_INPUT_FORMAT;
    afe_mode_t mode = CONFIG_VP_AFE_HIGH_PERF ? AFE_MODE_HIGH_PERF
                                              : AFE_MODE_LOW_COST;
    afe_config_t *cfg = afe_config_init(fmt, s_models, AFE_TYPE_SR, mode);
    LOG_STAGE("stage=2.0 afe_config_init -> %p", (void *)cfg);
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

    LOG_STAGE("stage=2.1 esp_afe_handle_from_config pre");
    s_afe = esp_afe_handle_from_config(cfg);
    LOG_STAGE("stage=2.1 esp_afe_handle_from_config -> %p", (void *)s_afe);
    if (s_afe != NULL) {
        LOG_STAGE("stage=2.2 afe->create_from_config pre");
        s_afe_data = s_afe->create_from_config(cfg);
        LOG_STAGE("stage=2.2 afe->create_from_config -> %p", (void *)s_afe_data);
        log_heap("after afe create_from_config");
    }
    afe_config_free(cfg);
    if (s_afe == NULL || s_afe_data == NULL) {
        ESP_LOGE(TAG, "AFE create failed");
        return ESP_FAIL;
    }
    LOG_STAGE("stage=2.3 afe->print_pipeline pre");
    s_afe->print_pipeline(s_afe_data);
    LOG_STAGE("stage=2.3 afe->print_pipeline post");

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

    /* 4. Buffers. Feed buffer stays in internal RAM for AFE throughput.
     * MN (stage 3) and commands (stage 4) now run before AFE — see top of init. */
    LOG_STAGE("stage=5.0 buffers pre");
    s_feed_buf = (int16_t *)heap_caps_malloc(
        (size_t)s_feed_chunksize * s_channels * sizeof(int16_t),
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_mn_cap = s_mn_chunksize * 8 + s_fetch_chunksize;
    LOG_STAGE("stage=5.1 feed_buf=%p (%d x %d ch), mn_cap=%d",
              (void *)s_feed_buf, s_feed_chunksize, s_channels, s_mn_cap);
    s_mn_buf = (int16_t *)heap_caps_malloc(
        (size_t)s_mn_cap * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    LOG_STAGE("stage=5.2 mn_buf=%p", (void *)s_mn_buf);
    log_heap("after buffer malloc");
    if (s_feed_buf == NULL || s_mn_buf == NULL) {
        ESP_LOGE(TAG, "audio buffer allocation failed (feed=%d mn=%d)",
                 s_feed_chunksize * s_channels, s_mn_cap);
        return ESP_ERR_NO_MEM;
    }

    /* 5. Both tasks pinned to core 1; UI / stats stay on core 0.
     * T-122：栈改用 WithCaps + MALLOC_CAP_SPIRAM，省下 10KB internal RAM
     * （feed 4KB + fetch 6KB），把峰值让给 BLE/显示。任务常驻不删除，
     * 无需 vTaskDeleteWithCaps 配对。idf_additions.h 已由 FreeRTOS.h 隐式包含。 */
    LOG_STAGE("stage=6.0 xTaskCreatePinnedToCoreWithCaps(feed) pre");
    BaseType_t b1 = xTaskCreatePinnedToCoreWithCaps(feed_task, "vp_feed", FEED_TASK_STACK, NULL,
                            FEED_PRIO, &s_feed_task, SR_CORE, MALLOC_CAP_SPIRAM);
    LOG_STAGE("stage=6.0 feed rc=%d handle=%p", (int)b1, (void *)s_feed_task);
    LOG_STAGE("stage=6.1 xTaskCreatePinnedToCoreWithCaps(fetch) pre");
    BaseType_t b2 = xTaskCreatePinnedToCoreWithCaps(fetch_task, "vp_fetch", FETCH_TASK_STACK, NULL,
                            FETCH_PRIO, &s_fetch_task, SR_CORE, MALLOC_CAP_SPIRAM);
    LOG_STAGE("stage=6.1 fetch rc=%d handle=%p", (int)b2, (void *)s_fetch_task);
    log_heap("after tasks create");
    stats_set_sr_tasks(s_feed_task, s_fetch_task);

    s_init_done = 1;
    LOG_STAGE("stage=7 done");
    hb_stop();
    ESP_LOGI(TAG, "SR engine ready. Wake word: %s | command window: %d ms",
             g_vp_words[VP_ID_WAKE].display, s_cmd_window_ms);
    return ESP_OK;
}

void sr_engine_get_tasks(TaskHandle_t *feed, TaskHandle_t *fetch)
{
    if (feed)  *feed = s_feed_task;
    if (fetch) *fetch = s_fetch_task;
}

void sr_engine_get_status(vp_sr_status_t *out)
{
    if (out == NULL) return;
    out->init_done    = s_init_done;
    out->feed_alive   = (s_feed_task  != NULL) && (eTaskGetState(s_feed_task)  != eDeleted);
    out->fetch_alive  = (s_fetch_task != NULL) && (eTaskGetState(s_fetch_task) != eDeleted);
    out->feed_frames  = s_feed_frames;
    out->fetch_frames = s_fetch_frames;
    out->wake_cnt     = s_wake_cnt;
    out->cmd_cnt      = s_cmd_cnt;
    out->timeout_cnt  = s_timeout_cnt;
    out->listening    = s_listening;
    out->channels     = s_channels;
    out->feed_chunk   = s_feed_chunksize;
    out->fetch_chunk  = s_fetch_chunksize;
    out->mn_chunk     = s_mn_chunksize;
}

/* T-125: 运行时阈值调节。底层 AFE/MN 的 set_* API 都是只写模型参数，
 * 可在 fetch/feed 任务运行期间调用，无需停机。改动只写 RAM，重启恢复 sdkconfig 值。 */
int sr_engine_set_wake_threshold(float threshold)
{
    /* esp-sr 文档：wakenet threshold 范围 0.4~0.9999，越小越灵敏。 */
    if (threshold < 0.40f) threshold = 0.40f;
    if (threshold > 0.9999f) threshold = 0.9999f;
    if (s_afe == NULL || s_afe_data == NULL || s_afe->set_wakenet_threshold == NULL) {
        ESP_LOGW(TAG, "wake threshold: AFE not ready");
        return ESP_ERR_INVALID_STATE;
    }
    /* index=1 对应 wakenet1（当前只有一个唤醒词模型）。返回 1=成功，-1=失败。 */
    int rc = s_afe->set_wakenet_threshold(s_afe_data, 1, threshold);
    if (rc < 0) {
        ESP_LOGW(TAG, "set_wakenet_threshold(%.4f) rc=%d", threshold, rc);
        return ESP_FAIL;
    }
    float old = s_wake_threshold;
    s_wake_threshold = threshold;
    ESP_LOGI(TAG, "wake threshold %.4f -> %.4f (lower=more sensitive)",
             old, threshold);
    return ESP_OK;
}

int sr_engine_set_cmd_threshold(int percent)
{
    /* CONFIG_VP_MN_THRESHOLD 语义：百分数/100 传给 set_det_threshold，越小越灵敏。 */
    if (percent < 1) percent = 1;
    if (percent > 99) percent = 99;
    if (s_mn == NULL || s_mn_data == NULL || s_mn->set_det_threshold == NULL) {
        ESP_LOGW(TAG, "cmd threshold: MultiNet not ready");
        return ESP_ERR_INVALID_STATE;
    }
    float th = (float)percent / 100.0f;
    int rc = s_mn->set_det_threshold(s_mn_data, th);
    if (rc < 0) {
        ESP_LOGW(TAG, "set_det_threshold(%.2f) rc=%d", th, rc);
        return ESP_FAIL;
    }
    int old = s_cmd_threshold;
    s_cmd_threshold = percent;
    ESP_LOGI(TAG, "cmd threshold %d%% -> %d%% (%.2f, lower=more sensitive)",
             old, percent, th);
    return ESP_OK;
}

int sr_engine_reset_thresholds(void)
{
    /* 尽力做运行时恢复；注意 MultiNet 阈值底层有下限（实测约 37%），
     * 无法在运行时把 cmd 降回 30%。真正生效靠 #VP,RST 之后的重启，
     * 由 sr_engine_init 用 CONFIG_VP_MN_THRESHOLD 重建。这里不因某一项
     * 失败而提前返回，保证 wake/gain 能恢复的先恢复。 */
    int ret = ESP_OK;

    /* wake 恢复模型内置默认：reset_wakenet_threshold(index=1)，返回 1=成功/-1=失败。 */
    if (s_afe == NULL || s_afe_data == NULL || s_afe->reset_wakenet_threshold == NULL) {
        ESP_LOGW(TAG, "reset wake: AFE not ready");
        ret = ESP_ERR_INVALID_STATE;
    } else {
        int rc = s_afe->reset_wakenet_threshold(s_afe_data, 1);
        if (rc < 0) {
            ESP_LOGW(TAG, "reset_wakenet_threshold rc=%d", rc);
            ret = ESP_FAIL;
        }
        /* 回包继续用 0 表示“模型默认”，与 NVS / UI 语义一致。 */
        s_wake_threshold = 0.0f;
    }

    /* cmd 恢复编译默认 CONFIG_VP_MN_THRESHOLD，独立于 wake 结果执行。 */
    if (s_mn == NULL || s_mn_data == NULL || s_mn->set_det_threshold == NULL) {
        ESP_LOGW(TAG, "reset cmd: MultiNet not ready");
        if (ret == ESP_OK) ret = ESP_ERR_INVALID_STATE;
    } else {
        int percent = CONFIG_VP_MN_THRESHOLD;
        float th = (float)percent / 100.0f;
        int rc = s_mn->set_det_threshold(s_mn_data, th);
        if (rc < 0) {
            /* 运行时降不下来是预期行为，重启才会真正生效，不算失败告警。 */
            ESP_LOGI(TAG, "reset cmd %d%% below runtime floor rc=%d (reboot applies)", percent, rc);
        } else {
            s_cmd_threshold = percent;
        }
    }

    ESP_LOGI(TAG, "voice thresholds reset attempted: cmd cache=%d%% (reboot applies defaults)",
             s_cmd_threshold);
    return ret;
}

void sr_engine_get_thresholds(float *wake_threshold, int *cmd_percent)
{
    if (wake_threshold) *wake_threshold = s_wake_threshold;
    if (cmd_percent)    *cmd_percent    = s_cmd_threshold;
}
