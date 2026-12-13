#include "audio_hw.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"

static const char *TAG = "audio_hw";

#define VP_SAMPLE_RATE      16000
#define VP_BITS             16
#define VP_ADC_GAIN_DB      24.0f   /* same as Waveshare 05_Spec_Analyzer */
#define VP_SELFTEST_FRAMES  256

static esp_codec_dev_handle_t s_mic = NULL;
static int s_channels = 2;

/* Live per-channel level meter: print [RMS] once per second from the AFE feed
 * path. This distinguishes "nobody spoke" from "wrong mic channel / wrong
 * AFE input_format" without flashing a dedicated test firmware. */
#define VP_LIVE_RMS_PERIOD_US 1000000
static double s_live_sumsq[4];
static int64_t s_live_count;
static int64_t s_live_last_us;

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
    if (s_live_last_us == 0) {
        s_live_last_us = now;
        return;
    }
    if (now - s_live_last_us < VP_LIVE_RMS_PERIOD_US) {
        return;
    }
    char str[128];
    int off = 0;
    for (int ch = 0; ch < s_channels && ch < 4; ch++) {
        double rms = s_live_count > 0 ? sqrt(s_live_sumsq[ch] / (double)s_live_count) : 0.0;
        off += snprintf(str + off, sizeof(str) - off, "ch%d=%.1f ", ch, rms);
    }
    ESP_LOGI(TAG, "[RMS] live %lld frames/ch, %s", (long long)s_live_count, str);
    memset(s_live_sumsq, 0, sizeof(s_live_sumsq));
    s_live_count = 0;
    s_live_last_us = now;
}

esp_err_t audio_hw_init(int channels)
{
    if (channels < 1 || channels > 4) {
        ESP_LOGE(TAG, "Unsupported channel count %d (1..4)", channels);
        return ESP_ERR_INVALID_ARG;
    }
    s_channels = channels;

    /* BSP owns the I2C bus (touch / audio / IMU / PMIC share it). */
    ESP_ERROR_CHECK(bsp_i2c_init());

    /* NULL lets the BSP install its default duplex I2S + gpio config;
     * esp_codec_dev_open() below reconfigures clock and slot to 16 kHz. */
    ESP_ERROR_CHECK(bsp_audio_init(NULL));

    s_mic = bsp_audio_codec_microphone_init();
    if (s_mic == NULL) {
        ESP_LOGE(TAG, "bsp_audio_codec_microphone_init() failed");
        return ESP_FAIL;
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
        ESP_LOGE(TAG, "esp_codec_dev_open() failed: %d", rc);
        return ESP_FAIL;
    }
    rc = esp_codec_dev_set_in_gain(s_mic, VP_ADC_GAIN_DB);
    if (rc != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_set_in_gain() failed: %d (continuing)", rc);
    }

    ESP_LOGI(TAG, "ES7210 ready: %d Hz, %d bit, %d ch, gain %.1f dB",
             VP_SAMPLE_RATE, VP_BITS, channels, (double)VP_ADC_GAIN_DB);
    return ESP_OK;
}

int audio_hw_channels(void)
{
    return s_channels;
}

esp_err_t audio_hw_read(int16_t *dst, int frames)
{
    if (s_mic == NULL || dst == NULL || frames <= 0) {
        return ESP_ERR_INVALID_STATE;
    }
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
    if (duration_ms <= 0) {
        ESP_LOGI(TAG, "[RMS] self-test skipped (VP_SELFTEST_DURATION_MS=0)");
        return ESP_OK;
    }
    if (s_mic == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const int frames = VP_SELFTEST_FRAMES;
    const size_t buf_bytes = (size_t)frames * s_channels * sizeof(int16_t);
    int16_t *buf = (int16_t *)heap_caps_malloc(buf_bytes, MALLOC_CAP_8BIT);
    if (buf == NULL) {
        ESP_LOGE(TAG, "self-test buffer alloc failed");
        return ESP_ERR_NO_MEM;
    }

    double sumsq[4] = {0};
    int64_t peak[4] = {0};
    int64_t count = 0;
    int64_t start = esp_timer_get_time();
    const int64_t deadline = start + (int64_t)duration_ms * 1000;

    while (esp_timer_get_time() < deadline) {
        if (audio_hw_read(buf, frames) != ESP_OK) {
            continue;
        }
        for (int i = 0; i < frames; i++) {
            for (int ch = 0; ch < s_channels && ch < 4; ch++) {
                int32_t v = buf[i * s_channels + ch];
                sumsq[ch] += (double)v * v;
                if (labs((long)v) > peak[ch]) {
                    peak[ch] = labs((long)v);
                }
            }
        }
        count += frames;
    }

    const int64_t elapsed_us = esp_timer_get_time() - start;
    char rms_str[160];
    int off = 0;
    for (int ch = 0; ch < s_channels && ch < 4; ch++) {
        double rms = (count > 0) ? sqrt(sumsq[ch] / (double)count) : 0.0;
        off += snprintf(rms_str + off, sizeof(rms_str) - off,
                        "ch%d=%.1f/peak%lld ", ch, rms, (long long)peak[ch]);
    }
    ESP_LOGI(TAG, "[RMS] %d ms, %lld frames/ch, %s", duration_ms,
             (long long)count, rms_str);
    ESP_LOGI(TAG, "[RMS] If every channel is ~0, check VP_AFE_INPUT_FORMAT / "
                   "ES7210 TDM wiring. A mic channel should rise while speaking; "
                   "the reference channel stays near 0 unless the speaker plays.");

    /* Also dump the first 8 raw interleaved samples — makes a wrong TDM
     * channel count obvious (e.g. 4-channel data read as 2 looks like halves). */
    if (audio_hw_read(buf, 8) == ESP_OK) {
        ESP_LOGI(TAG, "[RAW] %d %d %d %d %d %d %d %d",
                 buf[0], buf[1], buf[2], buf[3], buf[4], buf[5], buf[6], buf[7]);
    }

    heap_caps_free(buf);
    (void)elapsed_us;
    return ESP_OK;
}
