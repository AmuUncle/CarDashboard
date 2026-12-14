#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "sdkconfig.h"

#include "ui.h"
#include "stats.h"
#include "audio_hw.h"
#include "sr_engine.h"
#include "voice_words.h"

static const char *TAG = "app_main";

static void apply_command(int word_id)
{
    switch (word_id) {
        case VP_ID_LIGHT_ON:
            ESP_LOGI(TAG, "[ACT] light_on -> ring/brightness up");
            break;
        case VP_ID_LIGHT_OFF:
            ESP_LOGI(TAG, "[ACT] light_off -> ring/brightness down");
            break;
        case VP_ID_COLOR:
            ESP_LOGI(TAG, "[ACT] color -> next palette entry");
            break;
        case VP_ID_MEMORY: {
            ESP_LOGI(TAG,
                     "[MEM] int=%u (min %u, largest %u) psram=%u (largest %u)",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
            break;
        }
        case VP_ID_TEST_START:
            ESP_LOGI(TAG, "[ACT] test_start -> continuous run marker on");
            break;
        case VP_ID_TEST_STOP:
            ESP_LOGI(TAG, "[ACT] test_stop -> continuous run marker off");
            break;
        case VP_ID_STANDBY:
            ESP_LOGI(TAG, "[ACT] standby -> force idle state");
            ui_set_state(VP_UI_IDLE);
            break;
        case VP_ID_CRUISE_ON:
            ESP_LOGI(TAG, "[ACT] cruise_on -> test only (no BLE link in VoiceProbe)");
            break;
        case VP_ID_CRUISE_OFF:
            ESP_LOGI(TAG, "[ACT] cruise_off -> test only (no BLE link in VoiceProbe)");
            break;
        case VP_ID_DIAL_NEXT:
            ESP_LOGI(TAG, "[ACT] dial_next -> test only (no BLE link in VoiceProbe)");
            break;
        default:
            break;
    }
}

static void sr_event_cb(const vp_sr_evt_t *ev, void *ctx)
{
    (void)ctx;
    switch (ev->type) {
        case VP_SR_WAKE:
            ui_set_state(VP_UI_WAKE);
            ui_show_word(VP_ID_WAKE, 1.0f, 0);
            break;
        case VP_SR_CMD:
            ui_show_word(ev->word_id, ev->prob, ev->latency_ms);
            apply_command(ev->word_id);
            break;
        case VP_SR_TIMEOUT:
            ui_show_timeout();
            break;
        default:
            break;
    }
}

void app_main(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);
    ESP_LOGI(TAG, "=========================================================");
    ESP_LOGI(TAG, " VoiceProbe-1.75C  |  ESP32-S3-Touch-AMOLED-1.75C");
    ESP_LOGI(TAG, " IDF %s | %d cores | flash %u MB | PSRAM %u KB",
             esp_get_idf_version(), chip.cores,
             (unsigned)(flash_size / (1024 * 1024)),
             (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024));
    ESP_LOGI(TAG, " AFE format \"%s\" (%d ch) | wake \"%s\" | window %d ms",
             CONFIG_VP_AFE_INPUT_FORMAT,
             (int)strlen(CONFIG_VP_AFE_INPUT_FORMAT),
             g_vp_words[VP_ID_WAKE].display, CONFIG_VP_CMD_WINDOW_MS);
    ESP_LOGI(TAG, "=========================================================");

    /* P1: display + Chinese round-screen UI */
    ui_init();
    ui_set_state(VP_UI_IDLE);

    /* P1/P5: 1 Hz resource monitor, CSV log + on-screen rows */
    stats_init();

    /* P2: I2S / ES7210 16 kHz bring-up and per-channel RMS self-test */
    int channels = (int)strlen(CONFIG_VP_AFE_INPUT_FORMAT);
    ESP_ERROR_CHECK(audio_hw_init(channels));
    audio_hw_selftest(CONFIG_VP_SELFTEST_DURATION_MS);

    /* P3/P4: esp-sr models -> AFE + WakeNet9 -> MultiNet7 command window */
    esp_err_t ret = sr_engine_init(sr_event_cb, NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "sr_engine_init() failed (%s). "
                      "Check that the `model` partition was flashed with `idf.py flash`.",
                 esp_err_to_name(ret));
        ui_set_state(VP_UI_IDLE);
        return;
    }

    ESP_LOGI(TAG, "All stages up. Say \"%s\" to wake, then one of the 10 commands.",
             g_vp_words[VP_ID_WAKE].display);
}
