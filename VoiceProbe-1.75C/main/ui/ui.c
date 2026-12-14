#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "bsp/esp-bsp.h"
#include "lvgl.h"

#include "voice_words.h"

LV_FONT_DECLARE(font_zh_24);
LV_FONT_DECLARE(font_zh_16);

static const char *TAG = "ui";

#define BG_COLOR      0x080B14
#define TEXT_MAIN     0xF1F5F9
#define TEXT_DIM      0x94A3B8
#define RING_IDLE     0x334155
#define RING_LISTEN   0x22D3EE

static lv_obj_t *s_scr;
static lv_obj_t *s_ring;
static lv_obj_t *s_state;
static lv_obj_t *s_word;
static lv_obj_t *s_sub;
static lv_obj_t *s_row1;
static lv_obj_t *s_row2;
static lv_obj_t *s_row3;
static lv_obj_t *s_hint;

static uint32_t s_hits[VP_WORD_COUNT];
static uint32_t s_last_sec[VP_WORD_COUNT];

/* Cache the three 1 Hz stats rows so lv_label_set_text() is only called when
 * the rendered string actually changes. LVGL invalidates a label even when
 * the new text is identical, which caused a needless partial redraw every
 * second (anti-aliased glyphs blending over the previous frame). */
static char s_last_r1[96];
static char s_last_r2[96];
static char s_last_r3[96];

static void fmt_uptime(char *buf, size_t n, uint32_t sec)
{
    snprintf(buf, n, "T+%02u:%02u:%02u",
             (unsigned)(sec / 3600), (unsigned)((sec / 60) % 60),
             (unsigned)(sec % 60));
}

static void refr_ready_cb(lv_event_t *e)
{
    (void)e;
    stats_report_refr();
}

static lv_obj_t *make_label(int y_offset, int width, const lv_font_t *font,
                            uint32_t color, lv_text_align_t align)
{
    lv_obj_t *lb = lv_label_create(s_scr);
    lv_obj_set_width(lb, width);
    lv_obj_align(lb, LV_ALIGN_CENTER, 0, y_offset);
    lv_obj_set_style_text_align(lb, align, 0);
    lv_obj_set_style_text_font(lb, font, 0);
    lv_obj_set_style_text_color(lb, lv_color_hex(color), 0);
    lv_label_set_long_mode(lb, LV_LABEL_LONG_WRAP);
    return lb;
}

static void set_ring_color(uint32_t color)
{
    lv_obj_set_style_border_color(s_ring, lv_color_hex(color), 0);
}

static void set_label_if_changed(lv_obj_t *label, const char *text,
                                 char *cache, size_t cache_size)
{
    if (cache_size == 0 || strcmp(text, cache) == 0) {
        return;
    }
    snprintf(cache, cache_size, "%s", text);
    lv_label_set_text(label, cache);
}

void ui_init(void)
{
    lv_display_t *disp = bsp_display_start();
    if (disp == NULL) {
        ESP_LOGE(TAG, "bsp_display_start() failed");
        return;
    }
    (void)bsp_display_brightness_set(80);

    if (bsp_display_lock(pdMS_TO_TICKS(500)) != ESP_OK) {
        ESP_LOGE(TAG, "cannot take LVGL mutex at init");
        return;
    }

    s_scr = lv_scr_act();
    lv_obj_set_style_bg_color(s_scr, lv_color_hex(BG_COLOR), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_scr, LV_OBJ_FLAG_SCROLLABLE);

    /* Circular status ring inside the 466x466 round panel. */
    s_ring = lv_obj_create(s_scr);
    lv_obj_set_size(s_ring, 382, 382);
    lv_obj_align(s_ring, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_radius(s_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_ring, 3, 0);
    lv_obj_set_style_border_color(s_ring, lv_color_hex(RING_IDLE), 0);
    lv_obj_remove_flag(s_ring, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_ring, LV_OBJ_FLAG_IGNORE_LAYOUT);

    const lv_font_t *zh = &font_zh_24;
    const lv_font_t *zh_small = &font_zh_16;

    s_state = make_label(-130, 240, zh_small, TEXT_DIM, LV_TEXT_ALIGN_CENTER);
    s_word  = make_label(-55, 320, zh, TEXT_MAIN, LV_TEXT_ALIGN_CENTER);
    s_sub   = make_label(10, 320, zh_small, TEXT_DIM, LV_TEXT_ALIGN_CENTER);
    s_row1  = make_label(65, 300, zh_small, TEXT_DIM, LV_TEXT_ALIGN_CENTER);
    s_row2  = make_label(90, 300, zh_small, TEXT_DIM, LV_TEXT_ALIGN_CENTER);
    s_row3  = make_label(115, 300, zh_small, TEXT_DIM, LV_TEXT_ALIGN_CENTER);
    s_hint  = make_label(150, 240, zh_small, TEXT_DIM, LV_TEXT_ALIGN_CENTER);

    /* bring the ring behind the labels (created first, so already behind) */
    lv_label_set_text(s_state, "待机");
    lv_label_set_text(s_word, "语音验证");
    lv_label_set_text(s_sub, "说 你好小鑫 唤醒");
    lv_label_set_text(s_row1, "内存 -- · PSRAM --");
    lv_label_set_text(s_row2, "CPU -- · FPS -- · AFE --");
    lv_label_set_text(s_row3, "唤醒 0 · 命令 0 · 超时 0");
    lv_label_set_text(s_hint, "等待唤醒词");

    lv_display_add_event_cb(disp, refr_ready_cb, LV_EVENT_REFR_READY, NULL);
    bsp_display_unlock();

    ESP_LOGI(TAG, "UI ready: 466x466 round AMOLED, REFR_READY fps hook installed");
}

void ui_set_state(vp_ui_state_t st)
{
    if (s_scr == NULL) return;
    if (bsp_display_lock(pdMS_TO_TICKS(200)) != ESP_OK) return;
    switch (st) {
        case VP_UI_IDLE:
            lv_label_set_text(s_state, "待机");
            lv_label_set_text(s_sub, "说 你好小鑫 唤醒");
            set_ring_color(RING_IDLE);
            break;
        case VP_UI_WAKE:
            lv_label_set_text(s_state, "唤醒成功");
            lv_label_set_text(s_sub, "请说命令词");
            set_ring_color(g_vp_words[VP_ID_WAKE].color);
            break;
        case VP_UI_LISTENING:
            lv_label_set_text(s_state, "监听中");
            lv_label_set_text(s_sub, "请说命令词");
            set_ring_color(RING_LISTEN);
            break;
    }
    bsp_display_unlock();
}

void ui_show_word(int word_id, float prob, int latency_ms)
{
    if (s_scr == NULL) return;
    const vp_word_t *w = vp_word_by_id(word_id);
    if (w == NULL) return;

    if (word_id >= 0 && word_id < VP_WORD_COUNT) {
        s_hits[word_id]++;
        s_last_sec[word_id] = (uint32_t)(esp_timer_get_time() / 1000000);
    }

    char sub[96];
    char hint[96];
    char up[24];
    fmt_uptime(up, sizeof(up), s_last_sec[word_id]);
    snprintf(sub, sizeof(sub), "置信 %.2f · 延迟 %dms", (double)prob, latency_ms);
    snprintf(hint, sizeof(hint), "最近 %s ×%u %s", w->display,
             (unsigned)s_hits[word_id], up);

    if (bsp_display_lock(pdMS_TO_TICKS(200)) != ESP_OK) return;
    lv_label_set_text(s_word, w->display);
    lv_obj_set_style_text_color(s_word, lv_color_hex(w->color), 0);
    lv_label_set_text(s_sub, sub);
    lv_label_set_text(s_hint, hint);
    set_ring_color(w->color);
    if (word_id == VP_ID_WAKE) {
        lv_label_set_text(s_state, "唤醒成功");
    } else {
        lv_label_set_text(s_state, "识别成功");
    }
    bsp_display_unlock();
}

void ui_show_timeout(void)
{
    if (s_scr == NULL) return;
    if (bsp_display_lock(pdMS_TO_TICKS(200)) != ESP_OK) return;
    lv_label_set_text(s_state, "待机");
    lv_label_set_text(s_word, "未识别");
    lv_obj_set_style_text_color(s_word, lv_color_hex(TEXT_MAIN), 0);
    lv_label_set_text(s_sub, "窗口超时 · 请重新唤醒");
    lv_label_set_text(s_hint, "等待唤醒词");
    set_ring_color(RING_IDLE);
    bsp_display_unlock();
}

void ui_set_stats(const vp_stat_t *s)
{
    if (s_scr == NULL || s == NULL) return;
    char r1[96], r2[96], r3[96];
    snprintf(r1, sizeof(r1), "内存 %uK · PSRAM %uK",
             (unsigned)(s->heap_int / 1024), (unsigned)(s->heap_psram / 1024));
    snprintf(r2, sizeof(r2), "CPU %.0f%% · FPS %u · AFE %u.%ums",
             (double)s->cpu_pct, (unsigned)s->fps,
             (unsigned)(s->afe_us_avg / 1000), (unsigned)(s->afe_us_avg % 1000 / 100));
    snprintf(r3, sizeof(r3), "唤醒 %u · 命令 %u · 超时 %u",
             (unsigned)s->wake_count, (unsigned)s->cmd_count,
             (unsigned)s->timeout_count);

    if (bsp_display_lock(pdMS_TO_TICKS(200)) != ESP_OK) return;
    set_label_if_changed(s_row1, r1, s_last_r1, sizeof(s_last_r1));
    set_label_if_changed(s_row2, r2, s_last_r2, sizeof(s_last_r2));
    set_label_if_changed(s_row3, r3, s_last_r3, sizeof(s_last_r3));
    bsp_display_unlock();
}
