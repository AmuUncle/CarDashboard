// ArduinoCompat.cpp —— 全局 ESP 对象 + GPIO 中断垫片（P2-B）
// 照抄 Arduino-ESP32 esp32-hal-gpio.h 的 attachInterrupt 语义，底层用 IDF gpio_isr_handler_add。
#include "ArduinoCompat.h"
#include "SPI.h"
#include "driver/gpio.h"

ESPClass ESP;
SPIClass SPI;

struct IrqEntry {
    uint8_t pin;
    void (*fn)(void);
};
static IrqEntry s_irqs[32] = {};
static int s_irq_count = 0;
static bool s_isr_service_installed = false;

static void IRAM_ATTR irq_dispatch(void *arg) {
    IrqEntry *e = (IrqEntry *)arg;
    if (e && e->fn) e->fn();
}

void attachInterrupt(uint8_t pin, void (*fn)(void), int mode) {
    if (!s_isr_service_installed) {
        esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return;
        s_isr_service_installed = true;
    }
    gpio_int_type_t type;
    switch (mode) {
        case RISING:  type = GPIO_INTR_POSEDGE; break;
        case FALLING: type = GPIO_INTR_NEGEDGE; break;
        case CHANGE:  type = GPIO_INTR_ANYEDGE; break;
        case ONLOW:   type = GPIO_INTR_LOW_LEVEL; break;
        case ONHIGH:  type = GPIO_INTR_HIGH_LEVEL; break;
        default:      type = GPIO_INTR_NEGEDGE; break;
    }
    gpio_set_intr_type((gpio_num_t)pin, type);
    gpio_intr_enable((gpio_num_t)pin);
    for (int i = 0; i < s_irq_count; i++) {
        if (s_irqs[i].pin == pin) { s_irqs[i].fn = fn; return; }
    }
    if (s_irq_count < 32) {
        s_irqs[s_irq_count].pin = pin;
        s_irqs[s_irq_count].fn = fn;
        gpio_isr_handler_add((gpio_num_t)pin, irq_dispatch, &s_irqs[s_irq_count]);
        s_irq_count++;
    }
}

void detachInterrupt(uint8_t pin) {
    for (int i = 0; i < s_irq_count; i++) {
        if (s_irqs[i].pin == pin) {
            gpio_isr_handler_remove((gpio_num_t)pin);
            s_irqs[i].fn = nullptr;
            return;
        }
    }
}
