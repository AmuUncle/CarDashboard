// Arduino-ESP32 esp32-hal-i2c 垫片：只实现 es8311.c 需要的两个函数。
// 总线来源不重复造轮子：直接复用 WireCompat 的 I2C0（板级事实 SDA15/SCL14），
// 与 HaloWatch-IDF/halo_touch.cpp、CircleBase/port_battery.c 的共享总线做法一致。
#include "esp32-hal-i2c.h"
#include "WireCompat.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

namespace {
const char *TAG = "arduino_hal_i2c";
SemaphoreHandle_t s_lock = nullptr;

SemaphoreHandle_t lock() {
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    return s_lock;
}

// 每次调用临时 add/remove device：ES8311 开机音只在 bootSoundBegin() 里跑一次，
// 不值得为它再维护一套设备句柄缓存；句柄用完即释放，避免和 Wire 的缓存互相干扰。
i2c_master_dev_handle_t openDevice(uint8_t port, uint16_t address, uint32_t freq) {
    if (port != I2C_NUM_0) return nullptr;
    i2c_master_bus_handle_t bus = Wire.busHandle();
    if (!bus) return nullptr;
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = address;
    cfg.scl_speed_hz = freq ? freq : Wire.clockHz();
    i2c_master_dev_handle_t dev = nullptr;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) return nullptr;
    return dev;
}
}  // namespace

extern "C" esp_err_t i2cWrite(uint8_t i2c_num, uint16_t address, const uint8_t *buff,
                              size_t size, uint32_t timeOutMillis) {
    SemaphoreHandle_t l = lock();
    if (l) xSemaphoreTake(l, portMAX_DELAY);
    i2c_master_dev_handle_t dev = openDevice(i2c_num, address, 0);
    esp_err_t err = dev ? i2c_master_transmit(dev, buff, size, timeOutMillis) : ESP_FAIL;
    if (dev) i2c_master_bus_rm_device(dev);
    if (l) xSemaphoreGive(l);
    if (err != ESP_OK) ESP_LOGW(TAG, "write addr=0x%02x size=%u err=0x%x", address, size, err);
    return err;
}

extern "C" esp_err_t i2cWriteReadNonStop(uint8_t i2c_num, uint16_t address,
                                         const uint8_t *wbuff, size_t wsize,
                                         uint8_t *rbuff, size_t rsize,
                                         uint32_t timeOutMillis, size_t *readCount) {
    if (readCount) *readCount = 0;
    SemaphoreHandle_t l = lock();
    if (l) xSemaphoreTake(l, portMAX_DELAY);
    i2c_master_dev_handle_t dev = openDevice(i2c_num, address, 0);
    esp_err_t err = dev ? i2c_master_transmit_receive(dev, wbuff, wsize, rbuff, rsize,
                                                      timeOutMillis) : ESP_FAIL;
    if (dev) i2c_master_bus_rm_device(dev);
    if (l) xSemaphoreGive(l);
    if (err == ESP_OK && readCount) *readCount = rsize;
    if (err != ESP_OK) ESP_LOGW(TAG, "writeRead addr=0x%02x err=0x%x", address, err);
    return err;
}
