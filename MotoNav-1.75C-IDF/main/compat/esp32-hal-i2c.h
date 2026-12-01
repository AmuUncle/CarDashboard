#pragma once
// Arduino-ESP32 3.3.12 cores/esp32/esp32-hal-i2c.h 的最小子集。
// 源工程 app/src/audio/es8311.c 只用到下面两个函数；签名逐字取自官方头，
// 保证源码零改动。实现见 compat/ArduinoHalI2c.cpp（复用 WireCompat 的 I2C0 总线）。
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t i2cWrite(uint8_t i2c_num, uint16_t address, const uint8_t *buff,
                   size_t size, uint32_t timeOutMillis);
esp_err_t i2cWriteReadNonStop(uint8_t i2c_num, uint16_t address,
                              const uint8_t *wbuff, size_t wsize,
                              uint8_t *rbuff, size_t rsize,
                              uint32_t timeOutMillis, size_t *readCount);

#ifdef __cplusplus
}
#endif
