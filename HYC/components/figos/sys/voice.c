// PLAN-019: offline speech for figOS. See voice.h and docs/移植记录/计划/PLAN-019-...md.
// The SR engine (WakeNet9 + MultiNet7) is copied from MotoNav's PLAN-077 with its temporary diagnostics removed;
// the mic feed uses audio.c's shared ES7210 (audio__voice_read) instead of a second I2S driver. core1 callback only
// enqueues an id; core0's frame loop drains it, runs the capsule, and drives the business through OS-level APIs.
#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)

#include "voice.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_codec_dev.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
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

#include "fig_gfx.h"
#include "fig_text.h"
#include "fig_widgets.h"
#include "figos.h"
#include "fig_cruise.h"
#include "fig_bt.h"
#include "fig_perm.h"
#include "settings.h"

// Private OS hook: defined in os.c but not declared in figos.h (same local extern as qs.c / power.c).
extern void fig__lock_now(void);

static const char *TAG = "voice";

// ===== word list (Q2: HYC app set; ids are also MultiNet command_ids, 0 = wake word) =====
typedef enum {
    VP_ID_WAKE = 0,
    VP_ID_CRUISE_ON = 1, VP_ID_CRUISE_OFF = 2, VP_ID_DIAL_NEXT = 3,
    VP_ID_TIMER = 4, VP_ID_POMODORO = 5, VP_ID_WEATHER = 6,
    VP_ID_MEMORY = 7, VP_ID_STANDBY = 8,
    VP_ID_NAV_OFF = 9,
    VP_WORD_COUNT = 10,
} vp_id_t;

typedef struct { int id; const char *display; const char *pinyin; uint32_t color; } vp_word_t;

// Pinyin for MultiNet7 Chinese: lowercase, space-separated syllables, no tones/digits/punctuation; ';' synonyms.
static const vp_word_t WORDS[VP_WORD_COUNT] = {
    [VP_ID_WAKE]      = { VP_ID_WAKE,      "你好小鑫", "",                                                     0xA78BFA },
    [VP_ID_CRUISE_ON] = { VP_ID_CRUISE_ON, "打开巡航", "da kai xun hang;kai shi xun hang;qi dong xun hang",  0x2DD4BF },
    [VP_ID_CRUISE_OFF]= { VP_ID_CRUISE_OFF,"关闭巡航", "guan bi xun hang;guan xun hang",                     0xF472B6 },
    [VP_ID_DIAL_NEXT] = { VP_ID_DIAL_NEXT, "切换表盘", "qie huan biao pan",                                  0xFDBA74 },
    [VP_ID_TIMER]     = { VP_ID_TIMER,     "打开计时器", "da kai ji shi qi;ji shi qi",                       0x22D3EE },
    [VP_ID_POMODORO]  = { VP_ID_POMODORO,  "打开番茄钟", "da kai fan qie zhong;fan qie zhong",              0xFB7185 },
    [VP_ID_WEATHER]   = { VP_ID_WEATHER,   "打开天气", "da kai tian qi;tian qi",                            0x60A5FA },
    [VP_ID_MEMORY]    = { VP_ID_MEMORY,    "显示内存", "xian shi nei cun",                                  0x4ADE80 },
    [VP_ID_STANDBY]   = { VP_ID_STANDBY,   "回到待机", "hui dao dai ji",                                    0x94A3B8 },
    [VP_ID_NAV_OFF]   = { VP_ID_NAV_OFF,   "关闭导航", "guan bi dao hang;guan dao hang;ting zhi dao hang",  0xF472B6 },
};

// ===== SR engine state =====
typedef enum { VP_SR_WAKE = 0, VP_SR_CMD, VP_SR_TIMEOUT } vp_sr_event_t;
typedef struct {
    vp_sr_event_t type;
    int word_id;
    int command_id;
    float prob;
    int latency_ms;
} vp_sr_evt_t;
typedef void (*vp_sr_cb_t)(const vp_sr_evt_t *ev, void *ctx);

static const esp_afe_sr_iface_t *s_afe;
static esp_afe_sr_data_t       *s_afe_data;
static const esp_mn_iface_t    *s_mn;
static model_iface_data_t      *s_mn_data;      // MultiNet engine: created at boot, resident (PLAN-020 2a reverted 2026-12-22)
static srmodel_list_t          *s_models;
static TaskHandle_t s_feed_task, s_fetch_task;
static QueueHandle_t s_cmd_q;

static int s_feed_chunk, s_fetch_chunk, s_channels, s_mn_chunk;
static int16_t *s_feed_buf, *s_mn_buf;
static int s_mn_cap, s_mn_len;
static volatile int s_listening;               // command window open (not engine-loaded state)
static int64_t s_window_start_us;
static int s_cmd_window_ms;

#define FEED_STACK 4096
#define FETCH_STACK 6144
#define SR_PRIO 5
#define SR_CORE 1

// diagnostics (read-only `voice` command; Q6: no threshold control)
static volatile int s_init_done;
static volatile uint32_t s_feed_frames, s_fetch_frames, s_wake_cnt, s_cmd_cnt, s_timeout_cnt;
static volatile uint32_t s_cb_enq, s_ui_deq, s_draw_calls, s_act_cnt;

static vp_sr_cb_t s_cb;
static void *s_cb_ctx;
static void emit(const vp_sr_evt_t *ev) { if (s_cb) s_cb(ev, s_cb_ctx); }

static void end_window(void)
{
    s_afe->enable_wakenet(s_afe_data);
    s_listening = 0;
}
static void on_wake(const afe_fetch_result_t *res)
{
    (void)res;
    s_wake_cnt++;
    s_afe->disable_wakenet(s_afe_data);
    vp_sr_evt_t ev = { VP_SR_WAKE, VP_ID_WAKE, 0, 1.0f, 0 };
    emit(&ev);
    // MultiNet is resident from boot; just open the command window. The 2a lazy-create experiment
    // (create here, destroy on window end) was reverted 2026-12-22: build_fsts() needed ~2.9 MB
    // mid-run when PSRAM was already loaded and crashed in fst_copy_fst (StoreProhibited).
    s_listening = 1;
    s_window_start_us = esp_timer_get_time();
}
static void on_timeout(void)
{
    s_timeout_cnt++;
    vp_sr_evt_t ev = { VP_SR_TIMEOUT, -1, 0, 0, 0 };
    emit(&ev);
    end_window();
}
static void on_command(const esp_mn_results_t *r)
{
    s_cmd_cnt++;
    for (int i = 0; i < r->num; i++) {
        int id = r->command_id[i];
        if (id < 0 || id >= VP_WORD_COUNT) continue;
        vp_sr_evt_t ev = { VP_SR_CMD, id, id, r->prob[i], 0 };
        emit(&ev);
    }
}
static void process_multinet(const int16_t *data, int samples)
{
    for (int i = 0; i < samples && s_mn_len < s_mn_cap; i++) s_mn_buf[s_mn_len++] = data[i];
    while (s_mn_len >= s_mn_chunk) {
        esp_mn_state_t st = s_mn->detect(s_mn_data, s_mn_buf);
        if (st == ESP_MN_STATE_DETECTED) {
            on_command(s_mn->get_results(s_mn_data));
            end_window();
            return;
        }
        if (st == ESP_MN_STATE_TIMEOUT) {
            on_timeout();
            return;
        }
        s_mn_len -= s_mn_chunk;
        if (s_mn_len > 0) memmove(s_mn_buf, s_mn_buf + s_mn_chunk, (size_t)s_mn_len * sizeof(int16_t));
    }
}
static void feed_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "feed up: %d x %dch @ core%d", s_feed_chunk, s_channels, SR_CORE);
    for (;;) {
        if (audio__voice_read(s_feed_buf, s_feed_chunk * s_channels) >= 0) {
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
    ESP_LOGI(TAG, "fetch up: %d/frame @ core%d", s_fetch_chunk, SR_CORE);
    for (;;) {
        afe_fetch_result_t *res = s_afe->fetch(s_afe_data);
        if (res == NULL || res->ret_value < 0) continue;
        s_fetch_frames++;
        if (res->wakeup_state == WAKENET_DETECTED) {
            on_wake(res);
            continue;   // the wake word's audio is not a command
        }
        if (s_listening) process_multinet(res->data, res->data_size / (int)sizeof(int16_t));
        if (s_listening && (esp_timer_get_time() - s_window_start_us) > (int64_t)s_cmd_window_ms * 1000) {
            on_timeout();
        }
    }
}
static esp_err_t register_commands(void)
{
    esp_mn_commands_alloc(s_mn, s_mn_data);
    esp_mn_commands_clear();
    for (int id = 1; id < VP_WORD_COUNT; id++) {
        const char *p = WORDS[id].pinyin;
        if (!p || !p[0]) continue;
        char tmp[128];
        strncpy(tmp, p, sizeof tmp - 1);
        tmp[sizeof tmp - 1] = '\0';
        char *save = NULL, *tok = strtok_r(tmp, ";", &save);
        while (tok) {
            if (esp_mn_commands_add(id, tok) != ESP_OK) ESP_LOGE(TAG, "invalid pinyin id=%d: %s", id, tok);
            tok = strtok_r(NULL, ";", &save);
        }
    }
    esp_mn_error_t *err = esp_mn_commands_update();
    if (err) {
        ESP_LOGE(TAG, "commands_update rejected %d phrase(s)", err->num);
        return ESP_FAIL;
    }
    esp_mn_active_commands_print();
    return ESP_OK;
}

static esp_err_t sr_engine_init(vp_sr_cb_t cb, void *ctx)
{
    s_cb = cb;
    s_cb_ctx = ctx;
    s_cmd_window_ms = CONFIG_VP_CMD_WINDOW_MS;
    s_models = esp_srmodel_init("model");
    if (!s_models || s_models->num <= 0) {
        ESP_LOGE(TAG, "esp_srmodel_init(model) found no models (did you `idf.py flash`?)");
        return ESP_FAIL;
    }
    for (int i = 0; i < s_models->num; i++) ESP_LOGI(TAG, "model[%d]: %s", i, s_models->model_name[i]);

    char *mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_CHINESE);
    if (!mn_name) mn_name = esp_srmodel_filter(s_models, ESP_MN_PREFIX, NULL);
    if (!mn_name) { ESP_LOGE(TAG, "no MultiNet model (check CONFIG_SR_MN_CN_*)"); return ESP_FAIL; }
    s_mn = esp_mn_handle_from_name(mn_name);
    if (!s_mn) { ESP_LOGE(TAG, "esp_mn_handle_from_name failed"); return ESP_FAIL; }

    const char *fmt = CONFIG_VP_AFE_INPUT_FORMAT;
    afe_mode_t mode = CONFIG_VP_AFE_HIGH_PERF ? AFE_MODE_HIGH_PERF : AFE_MODE_LOW_COST;
    afe_config_t *cfg = afe_config_init(fmt, s_models, AFE_TYPE_SR, mode);
    if (!cfg) { ESP_LOGE(TAG, "afe_config_init(%s) failed", fmt); return ESP_FAIL; }
    cfg->wakenet_init = true;
    cfg->wakenet_model_name = esp_srmodel_filter(s_models, ESP_WN_PREFIX, NULL);
    cfg->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    cfg->afe_perferred_core = SR_CORE;
    if (!cfg->wakenet_model_name) {
        ESP_LOGE(TAG, "no WakeNet model (check CONFIG_SR_WN_*)");
        afe_config_free(cfg);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "wakenet: %s", cfg->wakenet_model_name);
    s_afe = esp_afe_handle_from_config(cfg);
    if (s_afe) s_afe_data = s_afe->create_from_config(cfg);
    afe_config_free(cfg);
    if (!s_afe || !s_afe_data) { ESP_LOGE(TAG, "AFE create failed"); return ESP_FAIL; }
    s_afe->print_pipeline(s_afe_data);

    s_feed_chunk = s_afe->get_feed_chunksize(s_afe_data);
    s_fetch_chunk = s_afe->get_fetch_chunksize(s_afe_data);
    s_channels = s_afe->get_feed_channel_num(s_afe_data);
    ESP_LOGI(TAG, "AFE: feed=%d x %dch, fetch=%d", s_feed_chunk, s_channels, s_fetch_chunk);
    if (s_channels != audio__voice_channels()) {
        ESP_LOGE(TAG, "AFE wants %d ch but audio has %d (VP_AFE_INPUT_FORMAT must be 2 chars)", s_channels, audio__voice_channels());
        return ESP_FAIL;
    }

    s_feed_buf = heap_caps_malloc((size_t)s_feed_chunk * s_channels * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_feed_buf) { ESP_LOGE(TAG, "audio buffers failed"); return ESP_ERR_NO_MEM; }

    // MultiNet is created here at boot, while PSRAM is still fresh — never on a wake word.
    // s_mn_cap needs s_fetch_chunk, so this must stay after the AFE setup above.
    int64_t t_mn = esp_timer_get_time();
    s_mn_data = s_mn->create(mn_name, s_cmd_window_ms);
    if (!s_mn_data) { ESP_LOGE(TAG, "MultiNet create failed (no PSRAM?)"); return ESP_FAIL; }
    s_mn->set_det_threshold(s_mn_data, (float)CONFIG_VP_MN_THRESHOLD / 100.0f);
    s_mn_chunk = s_mn->get_samp_chunksize(s_mn_data);
    s_mn_cap = s_mn_chunk * 8 + s_fetch_chunk;
    s_mn_buf = heap_caps_malloc((size_t)s_mn_cap * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!s_mn_buf) { ESP_LOGE(TAG, "MultiNet buffer failed"); return ESP_ERR_NO_MEM; }
    s_mn_len = 0;
    if (register_commands() != ESP_OK) { ESP_LOGE(TAG, "MultiNet commands failed"); return ESP_FAIL; }

    // PLAN-020 (crash fix 2026-12-22): esp-sr does not allocate the command fst in esp_mn_commands_update() — it
    // defers "Build fst from commands." to the FIRST detect(). In the old flow that first detect was the first wake
    // word, by which point opened apps and art dials had driven PSRAM so low the build's malloc returned NULL and
    // esp-sr dereferenced it (StoreProhibited in the fst copy loop; the log showed PSRAM free 84 KB right before).
    // Force the build here instead — at boot, while PSRAM is fresh — by pushing silence through detect(). Results are
    // discarded (this calls s_mn->detect directly, never on_command/emit), and the resident engine re-allocates nothing
    // on a later wake.
    if (s_mn_buf && s_mn_chunk > 0) {
        memset(s_mn_buf, 0, (size_t)s_mn_chunk * sizeof(int16_t));
        for (int warm = 0; warm < 8; warm++) s_mn->detect(s_mn_data, s_mn_buf);
        s_mn_len = 0;
    }
    ESP_LOGI(TAG, "MultiNet ready in %d ms (chunk=%d)", (int)((esp_timer_get_time() - t_mn) / 1000), s_mn_chunk);

    // stacks in PSRAM (T-122): don't eat the internal RAM BLE/panel need.
    xTaskCreatePinnedToCoreWithCaps(feed_task, "vp_feed", FEED_STACK, NULL, SR_PRIO, &s_feed_task, SR_CORE, MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCoreWithCaps(fetch_task, "vp_fetch", FETCH_STACK, NULL, SR_PRIO, &s_fetch_task, SR_CORE, MALLOC_CAP_SPIRAM);
    s_init_done = 1;
    ESP_LOGI(TAG, "SR ready. wake=%s, %d words, window=%dms", WORDS[VP_ID_WAKE].display, VP_WORD_COUNT, s_cmd_window_ms);
    return ESP_OK;
}

// ===== core1 callback: enqueue only =====
static void on_sr_event(const vp_sr_evt_t *ev, void *ctx)
{
    (void)ctx;
    if (!s_cmd_q || !ev) return;
    if (ev->type != VP_SR_WAKE && ev->type != VP_SR_CMD) return;
    int id = (ev->type == VP_SR_WAKE) ? VP_ID_WAKE : ev->word_id;
    if (id < 0 || id >= VP_WORD_COUNT) return;
    if (xQueueSend(s_cmd_q, &id, 0) == pdTRUE) s_cb_enq++;
}

// ===== core0 display state + capsule =====
#define CAPSULE_HOLD_MS 3000UL
#define CAPSULE_Q_LEN 4
static int s_result_id = -1;         // -1 = nothing; else 0..VP_WORD_COUNT-1
static uint32_t s_shown_at;

static void apply_business(int id)
{
    switch (id) {
        case VP_ID_CRUISE_ON:  fig__app_request_open("cruise"); break;
        case VP_ID_CRUISE_OFF: fig__cruise_exit(); fig__app_request_close("cruise"); break;
        case VP_ID_DIAL_NEXT: {
            char b[24] = "";
            if (settings_get("face", b, sizeof b)) {
                static const char *order[] = { "mn0", "mn14", "mn4", "mn5", "mn7", "mn11", "mn12", "mn13", "md", "bd", "co", "cd" };  // PLAN-021: mn9 removed; PLAN-022: mn14 added; mn10 moved to apps/robot
                int n = (int)(sizeof order / sizeof order[0]);
                int k = 0;
                for (int i = 0; i < n; i++) if (!strcmp(b, order[i])) { k = i; break; }
                fig__face_set(order[(k + 1) % n]);
            }
            break;
        }
        case VP_ID_TIMER:     fig__app_request_open("timer"); break;
        case VP_ID_POMODORO:  fig__app_request_open("pomodoro"); break;
        case VP_ID_WEATHER:   fig__app_request_open("weather"); break;
        case VP_ID_MEMORY:    break;   // capsule only; $MEM/$STAT stay the diagnostics
        case VP_ID_STANDBY:   fig__lock_now(); break;
        // 只通知手机结束导航，固件不自行退页面；等 App 真正结束后回发 "C" 才清快照并关导航页。
        case VP_ID_NAV_OFF:   fig_bt_notify((const uint8_t *)"T,NE", 4); break;
        default: return;
    }
    s_act_cnt++;
}

void voiceInit(void)
{
    s_cmd_q = xQueueCreate(CAPSULE_Q_LEN, sizeof(int));
    if (!s_cmd_q) { ESP_LOGE(TAG, "queue create failed"); return; }
    audio__voice_stream(true);   // keep the shared ES7210 open for the feed task; recording now yields
    esp_err_t e = sr_engine_init(on_sr_event, NULL);
    if (e != ESP_OK) ESP_LOGE(TAG, "sr_engine_init failed: %d", (int)e);
}

void voiceStep(float dt)
{
    (void)dt;
    if (!s_cmd_q) return;
    int id;
    while (xQueueReceive(s_cmd_q, &id, 0) == pdTRUE) {
        s_result_id = id;
        s_shown_at = (uint32_t)(esp_timer_get_time() / 1000);
        s_ui_deq++;
        apply_business(id);   // core0 only, same task as touch / BLE
    }
    if (s_result_id >= 0 && (esp_timer_get_time() / 1000 - (int64_t)s_shown_at) >= CAPSULE_HOLD_MS) {
        s_result_id = -1;     // full repaint each frame erases it; no local clear
    }
}

bool voiceCapsuleShowing(void) { return s_result_id >= 0; }
bool voiceReady(void) { return s_init_done != 0; }

void voiceDraw(void)
{
    if (s_result_id < 0 || s_result_id >= VP_WORD_COUNT) return;
    const vp_word_t *w = &WORDS[s_result_id];
    fig_color_t edge = fig_hex(w->color);
    fig_color_t black = fig_hex(0x0A0A0A);
    fig_xf_t f = FIG_XF_ID;
    const float pillW = 232, pillH = 48, x = 233 - pillW / 2, y = 44, r = pillH / 2;
    fig_rrect(&f, x, y, pillW, pillH, r, black, 1);
    fig_rrect(&f, x + 2, y + 2, pillW - 4, pillH - 4, r - 2, black, 1);
    fig_text_c(&FIG_TYPE_CN_TITLE_SMALL, w->display, &f, 233, y + 10, edge, 1);
    s_draw_calls++;
}

void voiceConsole(const char *a, const char *b)
{
    (void)a; (void)b;
    printf("@OK voice {\"init\":%d,\"ready\":%d,\"feed\":%u,\"fetch\":%u,\"wake\":%u,\"cmd\":%u,\"timeout\":%u,\"enq\":%u,\"deq\":%u,\"draw\":%u,\"act\":%u,\"listening\":%d,\"mn_loaded\":%d}\n",
           s_init_done, voiceReady() ? 1 : 0, (unsigned)s_feed_frames, (unsigned)s_fetch_frames,
           (unsigned)s_wake_cnt, (unsigned)s_cmd_cnt, (unsigned)s_timeout_cnt,
           (unsigned)s_cb_enq, (unsigned)s_ui_deq, (unsigned)s_draw_calls, (unsigned)s_act_cnt,
           s_listening ? 1 : 0, s_mn_data ? 1 : 0);
}

#endif // !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)
