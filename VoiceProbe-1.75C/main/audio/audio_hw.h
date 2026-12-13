#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Bring up I2C + I2S + ES7210 and open the mic device at 16 kHz / 16 bit.
 *
 * @param channels Number of interleaved channels to read (must equal the length
 *                  of VP_AFE_INPUT_FORMAT, e.g. "MR" -> 2).
 */
esp_err_t audio_hw_init(int channels);

/** @brief Interleaved channel count configured at init. */
int audio_hw_channels(void);

/**
 * @brief Read `frames` interleaved frames.
 *
 * @param dst    Buffer of at least frames * audio_hw_channels() int16_t samples.
 * @param frames Number of per-channel samples to read.
 */
esp_err_t audio_hw_read(int16_t *dst, int frames);

/**
 * @brief P2 self-test: read raw I2S for `duration_ms` and print per-channel RMS.
 *
 * Use this to confirm which channel is the microphone and which one is the
 * playback (echo) reference before trusting the AFE layout.
 */
esp_err_t audio_hw_selftest(int duration_ms);

#ifdef __cplusplus
}
#endif
