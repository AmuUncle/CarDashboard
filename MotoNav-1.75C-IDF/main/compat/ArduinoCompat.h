#pragma once
// MotoNav-1.75C-IDF — Arduino 最小兼容层（不引入 arduino-esp32 组件）
// 取材：
//   - HaloWatch-IDF/README.md §相比原版的改造点（Serial/millis/delay/GPIO LL 的 IDF 替代）
//   - HaloWatch-IDF/sdkconfig.defaults（FREERTOS_HZ=1000 + delay() 钳 1 tick 双保险）
//   - CircleBase/firmware/main/port/port_esp.c（GPIO LL 用法）
//   - New-MotoNav 源工程实际用到的 API 清单（PLAN-000 §4.4）
// 只覆盖源工程真正用到的 API；不写大而全的 Arduino.h。

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <algorithm>
#include <string>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_rom_sys.h"
#include "esp_debug_helpers.h"
#include "driver/gpio.h"
#include "hal/gpio_ll.h"

// 源工程用 CONFIG_NIMBLE_ENABLED 门控 2M PHY / DLE / WRITE_ENC 等 NimBLE 特有代码。
// IDF 5.5.6 的对应符号是 CONFIG_BT_NIMBLE_ENABLED；这里给出同名宏以保持业务代码零改动。
#ifndef CONFIG_NIMBLE_ENABLED
#define CONFIG_NIMBLE_ENABLED 1
#endif

// ---- Arduino-ESP32 core 3.3.12 版本口径（build.py manifest，PLAN-000 §9 第 6 项）----
// 必须：GFX 库 Arduino_DataBus.h:147 用 (ESP_ARDUINO_VERSION_MAJOR < 3) 区分 core 2/3 的
// i80 结构体重复定义，纯 IDF 环境未定义该宏会误入 soc/dport_reg.h（S3 无此头，必炸）。
// 宏格式照抄 arduino-esp32 core/core_version.h（3.3.12）。
#define ESP_ARDUINO_VERSION_MAJOR 3
#define ESP_ARDUINO_VERSION_MINOR 3
#define ESP_ARDUINO_VERSION_PATCH 12
#ifndef ESP_ARDUINO_VERSION_VAL
#define ESP_ARDUINO_VERSION_VAL(major, minor, patch) ((major << 16) | (minor << 8) | (patch))
#endif
#define ESP_ARDUINO_VERSION ESP_ARDUINO_VERSION_VAL(ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH)

// ---- Arduino ESP32 系列总宏（GFX/SensorLib 平台条件分支依赖它）----
#ifndef ESP32
#define ESP32 1
#endif

// ---- GFX 库 databus 直用的 GPIO 寄存器宏（Arduino_ESP32QSPI.cpp:23-38 CS 高速翻转）----
// 寄存器宏原件：IDF 5.5.6 components/soc/esp32s3/register/soc/gpio_reg.h:61/69/85/93。
// digitalPinToBitMask 语义照抄 arduino-esp32 esp32-hal-gpio.h。
#include "soc/gpio_reg.h"
#ifndef digitalPinToBitMask
#define digitalPinToBitMask(P) (1ULL << (P))
#endif

// ---- core esp32-hal-log 的 log_e/log_w/log_i 转发（Arduino_Canvas.cpp 6 处、QSPI 1 处）----
#include "esp_log.h"
#ifndef log_e
#define log_e(format, ...) ESP_LOGE("gfx", format, ##__VA_ARGS__)
#endif
#ifndef log_w
#define log_w(format, ...) ESP_LOGW("gfx", format, ##__VA_ARGS__)
#endif
#ifndef log_i
#define log_i(format, ...) ESP_LOGI("gfx", format, ##__VA_ARGS__)
#endif
#ifndef log_d
#define log_d(format, ...) ESP_LOGD("sensor", format, ##__VA_ARGS__)
#endif

// ---- Arduino SPI 库的 SPI_MODE 宏（GFX Arduino_ESP32QSPI.h:14 直用；IDF 无此宏）----
// 照抄 arduino-esp32 cores/esp32/SPI.h 的定义（值即 CPHA/CPOL 组合）。
#ifndef SPI_MODE0
#define SPI_MODE0 0x0
#endif
#ifndef SPI_MODE1
#define SPI_MODE1 0x1
#endif
#ifndef SPI_MODE2
#define SPI_MODE2 0x2
#endif
#ifndef SPI_MODE3
#define SPI_MODE3 0x3
#endif

// Shutdown.h:37,42 用的原生符号（IDF 未导出到公共头，前置声明，照抄源工程思路）
extern "C" {
int nimble_port_stop(void);
esp_err_t esp_bt_controller_disable(void);
}

// Arduino 数学宏（源工程 VectorDrawing/ProgressRings/MapFrame 共 37+ 处 PI）
#ifndef PI
#define PI 3.14159265358979323846f
#endif
#ifndef TWO_PI
#define TWO_PI (2.0f * PI)
#endif
#ifndef HALF_PI
#define HALF_PI (PI / 2.0f)
#endif
#ifndef radians
#define radians(deg) ((deg) * PI / 180.0f)
#endif
#ifndef degrees
#define degrees(rad) ((rad) * 180.0f / PI)
#endif

// Arduino ESP 对象（Bluetooth.h:149 / CommandReceiver.h:193,205 的 ESP.restart()）
// esp_restart() 由上方已 include 的 esp_system.h 提供
class ESPClass {
public:
    void restart() {
        // PLAN-078-diag：任何 Arduino 层 ESP.restart() 都同步刷 ROM 日志 + backtrace，
        // 方便事后定位到底是哪个 UI / 命令路径触发。验证完可删。
        esp_rom_printf("[ESP.restart] backtrace:\r\n");
        esp_backtrace_print(20);
        esp_restart();
    }
};
extern ESPClass ESP;   // 定义在 ArduinoCompat.cpp

// Arduino 中断常量与 attachInterrupt（IncomingCall.h:31 触摸 INT）
// Print 进制基数（SensorWireHelper.cpp:69 print(i, HEX)）
#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

#define CHANGE 1
#define FALLING 2
#define RISING 3
#define ONLOW 4
#define ONHIGH 5
// 实现在 ArduinoCompat.cpp（用 gpio_install_isr_service + gpio_isr_handler_add）
void attachInterrupt(uint8_t pin, void (*fn)(void), int mode);
void detachInterrupt(uint8_t pin);

typedef uint8_t byte;
typedef bool boolean;
#define LOW  0
#define HIGH 1
#define INPUT          0x01
#define OUTPUT         0x03
#define INPUT_PULLUP   0x02
#define OUTPUT_OPEN_DRAIN 0x07

// ---- 时间（Arduino 语义：ms/us 单调递增；HZ=1000 下 delay(1) 必须真的阻塞 1 tick）----
inline uint32_t millis() { return (uint32_t)(esp_timer_get_time() / 1000ULL); }
inline uint32_t micros() { return (uint32_t)esp_timer_get_time(); }
inline void delay(uint32_t ms) {
    if (ms == 0) return;
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}
inline void delayMicroseconds(uint32_t us) {
    uint64_t end = esp_timer_get_time() + us;
    while (esp_timer_get_time() < end) { __asm__ __volatile__("nop"); }
}

// ---- 常用 Arduino 宏/函数（HaloWatch-IDF 保留 int/float 混合语义的做法）----
template <typename T, typename L, typename H>
inline T constrain(T v, L lo, H hi) { return v < (T)lo ? (T)lo : (v > (T)hi ? (T)hi : v); }
using std::min;
using std::max;
inline long map(long x, long in_min, long in_max, long out_min, long out_max) {
    return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}
inline long random(long max) { return max > 0 ? (long)(esp_random() % (uint32_t)max) : 0; }
inline long random(long min, long max) { return max > min ? min + (long)(esp_random() % (uint32_t)(max - min)) : min; }
inline void randomSeed(uint32_t) {}

// ---- PSRAM 分配（源工程 40 处 ps_malloc）----
inline void *ps_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
inline void *ps_calloc(size_t n, size_t sz) { return heap_caps_calloc(n, sz, MALLOC_CAP_SPIRAM); }
inline void *ps_realloc(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }

// ---- GPIO（HaloWatch-IDF：5.5.6 上 GPIO_OUT_W1TS_REG 等宏不在 include path，用 LL API）----
inline void pinMode(uint8_t pin, uint8_t mode) {
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << pin;
    cfg.mode = (mode == OUTPUT || mode == OUTPUT_OPEN_DRAIN) ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
    cfg.pull_up_en = (mode == INPUT_PULLUP) ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&cfg);
}
inline int digitalRead(uint8_t pin) { return gpio_ll_get_level(&GPIO, (gpio_num_t)pin); }
inline void digitalWrite(uint8_t pin, uint8_t val) { gpio_ll_set_level(&GPIO, (gpio_num_t)pin, val ? 1 : 0); }

// ---- 幂等 GPIO ISR 服务（display TE 与 touch INT 都要装，装两次会报错）----
inline void motonav_gpio_isr_service() {
    static bool installed = false;
    if (installed) return;
    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) installed = true;
}

// ---- 兼容头聚合：业务头文件里的 #include <Arduino.h> 将统一替换为 ArduinoCompat.h ----
#include "StringCompat.h"
#include "SerialCompat.h"
#include "WireCompat.h"
#include "PrefsCompat.h"
