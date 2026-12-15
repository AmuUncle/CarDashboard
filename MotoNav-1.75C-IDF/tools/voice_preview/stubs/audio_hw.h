#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int esp_err_t;
#define ESP_OK 0
inline esp_err_t audio_hw_init(int) { return 0; }
inline esp_err_t audio_hw_selftest(int) { return 0; }
inline esp_err_t audio_hw_set_gain(float) { return 0; }
inline float audio_hw_get_gain(void) { return 24.0f; }
#ifdef __cplusplus
}
#endif
