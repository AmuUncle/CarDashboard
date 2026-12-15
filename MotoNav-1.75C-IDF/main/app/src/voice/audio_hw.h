#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Init I2S + ES7210 mic at 16 kHz / 16 bit / 2ch (PLAN-077, no BSP).
 * @param channels interleaved channel count (must match AFE input format length, e.g. "MN" -> 2).
 */
esp_err_t audio_hw_init(int channels);

/** @brief Interleaved channel count configured at init. */
int audio_hw_channels(void);

/** @brief Read `frames` interleaved frames into dst (frames * channels int16_t). */
esp_err_t audio_hw_read(int16_t *dst, int frames);

/** @brief Optional RMS self-test: read raw I2S for duration_ms, print per-channel RMS. */
esp_err_t audio_hw_selftest(int duration_ms);

/** @brief Last 1s-window per-channel RMS observed on the feed path (T-123 $VOICE).
 *  @param out_rms caller buffer of at least 4 doubles; channels beyond audio_hw_channels() are 0. */
void audio_hw_last_rms(double *out_rms);

/** @brief Set ES7210 input gain in dB at runtime (T-125). Clamped to 0..48 dB.
 *  Returns ESP_OK on success. Change is RAM-only; reboot restores VP_ADC_GAIN_DB. */
esp_err_t audio_hw_set_gain(float db);

/** @brief Restore ES7210 input gain to VP_ADC_GAIN_DB (24 dB). */
esp_err_t audio_hw_reset_gain(void);

/** @brief Currently applied input gain in dB (default VP_ADC_GAIN_DB). */
float audio_hw_get_gain(void);

#ifdef __cplusplus
}
#endif
