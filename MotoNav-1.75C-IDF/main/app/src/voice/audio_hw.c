/*
 * audio_hw.c — PLAN-077 / T-103
 * ES7210 dual-mic capture over I2S, WITHOUT the Waveshare BSP.
 *
 * 为什么不用 BSP：BSP 的 bsp_i2c_init() 会二次 i2c_new_master_bus() 冲突主工程
 * WireCompat 已建的 I2C0；且 BSP 依赖 LVGL 显示栈，主工程用自己的 GFX。
 * 这里复用 Wire.busHandle()（voice_i2c_bridge）+ 自建 I2S + esp_codec_dev 直驱 ES7210。
 * I2S 引脚/格式与 BSP 等价（VoiceProbe 实测 2ch/16kHz/16bit 正常）。
 */
#include "audio_hw.h"
#include "voice_i2c_bridge.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "driver/i2s_std.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es7210_adc.h"

static const char *TAG = "audio_hw";

#define VP_SAMPLE_RATE      16000
#define VP_BITS             16
#define VP_ADC_GAIN_DB      24.0f
#define VP_SELFTEST_FRAMES  256

/* I2S 引脚（照抄 BSP esp32_s3_touch_amoled_1_75c.h，与主工程 pin_config.h 同板） */
#define VP_I2S_PORT         (I2S_NUM_0)
#define VP_I2S_MCLK         (GPIO_NUM_16)
#define VP_I2S_SCLK         (GPIO_NUM_9)
#define VP_I2S_LCLK         (GPIO_NUM_45)
#define VP_I2S_DOUT         (GPIO_NUM_8)
#define VP_I2S_DSIN         (GPIO_NUM_10)

static esp_codec_dev_handle_t s_mic = NULL;
static float s_gain_db = VP_ADC_GAIN_DB;   /* T-125: 当前增益，重启恢复 VP_ADC_GAIN_DB */
static i2s_chan_handle_t s_rx_chan = NULL;
static i2s_chan_handle_t s_tx_chan = NULL;
static int s_channels = 2;

/* Live per-channel level meter: one [RMS] line per second from the feed path. */
#define VP_LIVE_RMS_PERIOD_US 1000000
static double s_live_sumsq[4];
static int64_t s_live_count;
static int64_t s_live_last_us;
static double s_live_last_rms[4];   /* T-123: 最近一个 1s 窗口的电平，供 $VOICE 读取 */

static void live_rms_feed(const int16_t *buf, int frames)
{
    for (int i = 0; i < frames; i++) {
        for (int ch = 0; ch < s_channels && ch < 4; ch++) {
            int32_t v = buf[i * s_channels + ch];
            s_live_sumsq[ch] += (double)v * v;
        }
    }
    s_live_count += frames;

    int64_t now = esp_timer_get_time();
    if (s_live_last_us == 0) { s_live_last_us = now; return; }
    if (now - s_live_last_us < VP_LIVE_RMS_PERIOD_US) return;

    char str[128];
    int off = 0;
    for (int ch = 0; ch < s_channels && ch < 4; ch++) {
        double rms = s_live_count > 0 ? sqrt(s_live_sumsq[ch] / (double)s_live_count) : 0.0;
        s_live_last_rms[ch] = rms;   /* T-123 */
        off += snprintf(str + off, sizeof(str) - off, "ch%d=%.1f ", ch, rms);
    }
    ESP_LOGI(TAG, "[RMS] live %lld frames/ch, %s", (long long)s_live_count, str);
    memset(s_live_sumsq, 0, sizeof(s_live_sumsq));
    s_live_count = 0;
    s_live_last_us = now;
}

/* 建立 duplex I2S（与 BSP bsp_audio_init 等价），返回 i2s data iface 供 esp_codec_dev 使用。 */
static const audio_codec_data_if_t *i2s_data_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(VP_I2S_PORT, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    if (i2s_new_channel(&chan_cfg, &s_tx_chan, &s_rx_chan) != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed");
        return NULL;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(VP_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = VP_I2S_MCLK, .bclk = VP_I2S_SCLK, .ws = VP_I2S_LCLK,
            .dout = VP_I2S_DOUT, .din = VP_I2S_DSIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    if (s_tx_chan && i2s_channel_init_std_mode(s_tx_chan, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "i2s tx init failed"); return NULL;
    }
    if (s_rx_chan && i2s_channel_init_std_mode(s_rx_chan, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "i2s rx init failed"); return NULL;
    }
    if (s_tx_chan && i2s_channel_enable(s_tx_chan) != ESP_OK) {
        ESP_LOGE(TAG, "i2s tx enable failed"); return NULL;
    }
    if (s_rx_chan && i2s_channel_enable(s_rx_chan) != ESP_OK) {
        ESP_LOGE(TAG, "i2s rx enable failed"); return NULL;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = VP_I2S_PORT,
        .rx_handle = s_rx_chan,
        .tx_handle = s_tx_chan,
    };
    return audio_codec_new_i2s_data(&i2s_cfg);
}

esp_err_t audio_hw_init(int channels)
{
    if (channels < 1 || channels > 4) {
        ESP_LOGE(TAG, "Unsupported channel count %d (1..4)", channels);
        return ESP_ERR_INVALID_ARG;
    }
    s_channels = channels;

    /* 复用主工程已建的 I2C0 bus（Wire.begin 在 MotoNav.ino setup 里调用） */
    i2c_master_bus_handle_t bus = voice_i2c_bus();
    if (bus == NULL) {
        ESP_LOGE(TAG, "I2C0 bus not ready (Wire.begin not called?)");
        return ESP_ERR_INVALID_STATE;
    }

    const audio_codec_data_if_t *data_if = i2s_data_init();
    if (data_if == NULL) return ESP_FAIL;

    audio_codec_i2c_cfg_t i2c_cfg = {
        .port = I2C_NUM_0,
        .addr = ES7210_CODEC_DEFAULT_ADDR,
        .bus_handle = bus,
    };
    const audio_codec_ctrl_if_t *ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if (ctrl_if == NULL) {
        ESP_LOGE(TAG, "audio_codec_new_i2c_ctrl failed"); return ESP_FAIL;
    }

    es7210_codec_cfg_t es7210_cfg = { .ctrl_if = ctrl_if };
    const audio_codec_if_t *es7210_dev = es7210_codec_new(&es7210_cfg);
    if (es7210_dev == NULL) {
        ESP_LOGE(TAG, "es7210_codec_new failed"); return ESP_FAIL;
    }

    esp_codec_dev_cfg_t codec_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = es7210_dev,
        .data_if = data_if,
    };
    s_mic = esp_codec_dev_new(&codec_cfg);
    if (s_mic == NULL) {
        ESP_LOGE(TAG, "esp_codec_dev_new failed"); return ESP_FAIL;
    }

    esp_codec_dev_sample_info_t fs = {
        .sample_rate     = VP_SAMPLE_RATE,
        .channel         = channels,
        .bits_per_sample = VP_BITS,
        .channel_mask    = 0,
        .mclk_multiple   = 0,
    };
    int rc = esp_codec_dev_open(s_mic, &fs);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed: %d", rc); return ESP_FAIL;
    }
    rc = esp_codec_dev_set_in_gain(s_mic, VP_ADC_GAIN_DB);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_set_in_gain failed: %d (continuing)", rc);
    }

    ESP_LOGI(TAG, "ES7210 ready (no BSP): %d Hz, %d bit, %d ch, gain %.1f dB",
             VP_SAMPLE_RATE, VP_BITS, channels, (double)VP_ADC_GAIN_DB);
    return ESP_OK;
}

int audio_hw_channels(void) { return s_channels; }

esp_err_t audio_hw_read(int16_t *dst, int frames)
{
    if (s_mic == NULL || dst == NULL || frames <= 0) return ESP_ERR_INVALID_STATE;
    const int bytes = frames * s_channels * (int)sizeof(int16_t);
    int rc = esp_codec_dev_read(s_mic, dst, bytes);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_read(%d bytes) failed: %d", bytes, rc);
        return ESP_FAIL;
    }
    live_rms_feed(dst, frames);
    return ESP_OK;
}

esp_err_t audio_hw_selftest(int duration_ms)
{
    if (duration_ms <= 0) { ESP_LOGI(TAG, "[RMS] self-test skipped"); return ESP_OK; }
    if (s_mic == NULL) return ESP_ERR_INVALID_STATE;

    const int frames = VP_SELFTEST_FRAMES;
    const size_t buf_bytes = (size_t)frames * s_channels * sizeof(int16_t);
    int16_t *buf = (int16_t *)heap_caps_malloc(buf_bytes, MALLOC_CAP_8BIT);
    if (buf == NULL) return ESP_ERR_NO_MEM;

    double sumsq[4] = {0};
    int64_t peak[4] = {0};
    int64_t count = 0;
    int64_t deadline = esp_timer_get_time() + (int64_t)duration_ms * 1000;
    while (esp_timer_get_time() < deadline) {
        if (audio_hw_read(buf, frames) != ESP_OK) continue;
        for (int i = 0; i < frames; i++) {
            for (int ch = 0; ch < s_channels && ch < 4; ch++) {
                int32_t v = buf[i * s_channels + ch];
                sumsq[ch] += (double)v * v;
                if (labs((long)v) > peak[ch]) peak[ch] = labs((long)v);
            }
        }
        count += frames;
    }

    char rms_str[160];
    int off = 0;
    for (int ch = 0; ch < s_channels && ch < 4; ch++) {
        double rms = (count > 0) ? sqrt(sumsq[ch] / (double)count) : 0.0;
        off += snprintf(rms_str + off, sizeof(rms_str) - off,
                        "ch%d=%.1f/peak%lld ", ch, rms, (long long)peak[ch]);
    }
    ESP_LOGI(TAG, "[RMS] %d ms, %lld frames/ch, %s", duration_ms, (long long)count, rms_str);
    heap_caps_free(buf);
    return ESP_OK;
}

void audio_hw_last_rms(double *out_rms)
{
    if (out_rms == NULL) return;
    for (int ch = 0; ch < 4; ch++) out_rms[ch] = s_live_last_rms[ch];
}

/* T-125: 运行时改 ES7210 输入增益。底层是 I2C 写寄存器，可随时调用。
 * 范围按 ES7210 PGA 常用区间钳到 0..48 dB；过大噪声也会放大，建议 24->30 逐级试。 */
esp_err_t audio_hw_set_gain(float db)
{
    if (db < 0.0f)   db = 0.0f;
    if (db > 48.0f)  db = 48.0f;
    if (s_mic == NULL) return ESP_ERR_INVALID_STATE;
    int rc = esp_codec_dev_set_in_gain(s_mic, db);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_set_in_gain(%.1f) failed: %d", db, rc);
        return ESP_FAIL;
    }
    float old = s_gain_db;
    s_gain_db = db;
    ESP_LOGI(TAG, "mic gain %.1f -> %.1f dB (higher=more sensitive)", old, db);
    return ESP_OK;
}

esp_err_t audio_hw_reset_gain(void)
{
    return audio_hw_set_gain(VP_ADC_GAIN_DB);
}

float audio_hw_get_gain(void) { return s_gain_db; }
