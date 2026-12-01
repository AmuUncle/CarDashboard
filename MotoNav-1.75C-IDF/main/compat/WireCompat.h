#pragma once
// Wire 兼容层：源工程 33 处（触摸 CST9217 / AXP2101 / QMI8658 / ES8311 共用 I2C 总线）。
// 实现参照 HaloWatch-IDF/components/halo/src/halo_touch.cpp:191-203（i2c_new_master_bus /
// i2c_master_bus_add_device）与 CircleBase/main/port/port_battery.c:63-74（共享总线 + 设备句柄）。
#include <stdint.h>
#include <stddef.h>
#include "driver/i2c_master.h"

class TwoWire {
public:
    // ES8311 的 Arduino HAL I2C 垫片复用本总线（与 HaloWatch/CircleBase 一样：I2C0 全板共享）。
    i2c_master_bus_handle_t busHandle() const { return bus_; }
    uint32_t clockHz() const { return freq_; }

    void begin(int sda, int scl, uint32_t freq = 400000);
    void begin();
    void end();
    void setClock(uint32_t freq);
    void beginTransmission(uint8_t address);
    uint8_t endTransmission(bool sendStop = true);
    size_t write(uint8_t data);
    size_t write(const uint8_t *data, size_t qty);
    uint8_t requestFrom(uint8_t address, uint8_t qty, uint8_t sendStop = 1);
    size_t readBytes(uint8_t *buf, size_t len);   // SensorWireHelper.cpp:54 regdump
    int available();
    int read();
    void flush();

private:
    i2c_master_dev_handle_t deviceFor(uint8_t addr);
    i2c_master_bus_handle_t bus_ = nullptr;
    uint32_t freq_ = 400000;
    uint8_t tx_addr_ = 0;
    uint8_t tx_buf_[64];
    size_t tx_len_ = 0;
    uint8_t rx_buf_[256];
    size_t rx_len_ = 0, rx_pos_ = 0;
    // 地址 → 设备句柄缓存（避免每次 endTransmission 重复 add_device）
    struct Dev { uint8_t addr; i2c_master_dev_handle_t h; };
    Dev devs_[8] = {};
    size_t dev_count_ = 0;
};

extern TwoWire Wire;
