// Wire 兼容层实现 —— i2c_master 配置逐项照抄 HaloWatch-IDF/halo_touch.cpp:191-203，
// 设备句柄缓存思路照抄 CircleBase/port_battery.c:63-74（共享总线懒初始化）。
#include "WireCompat.h"
#include <cstring>
#include <algorithm>
#include "esp_err.h"

void TwoWire::begin(int sda, int scl, uint32_t freq) {
    freq_ = freq;
    if (bus_) return;
    i2c_master_bus_config_t bc = {};
    bc.i2c_port = I2C_NUM_0;
    bc.sda_io_num = (gpio_num_t)sda;
    bc.scl_io_num = (gpio_num_t)scl;
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;
    bc.flags.enable_internal_pullup = 1;
    if (i2c_new_master_bus(&bc, &bus_) != ESP_OK) bus_ = nullptr;
}
void TwoWire::begin() { begin(15, 14, freq_); }  // 1.75C 默认 SDA15/SCL14（板级事实 §3）
void TwoWire::end() { bus_ = nullptr; dev_count_ = 0; }
void TwoWire::setClock(uint32_t freq) { freq_ = freq; }

i2c_master_dev_handle_t TwoWire::deviceFor(uint8_t addr) {
    if (!bus_) return nullptr;
    for (size_t i = 0; i < dev_count_; ++i)
        if (devs_[i].addr == addr) return devs_[i].h;
    if (dev_count_ >= sizeof(devs_) / sizeof(devs_[0])) return nullptr;
    i2c_device_config_t dc = {};
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = addr;
    dc.scl_speed_hz = freq_;
    i2c_master_dev_handle_t h = nullptr;
    if (i2c_master_bus_add_device(bus_, &dc, &h) != ESP_OK) return nullptr;
    devs_[dev_count_].addr = addr;
    devs_[dev_count_].h = h;
    ++dev_count_;
    return h;
}

void TwoWire::beginTransmission(uint8_t address) { tx_addr_ = address; tx_len_ = 0; }
size_t TwoWire::write(uint8_t data) {
    if (tx_len_ >= sizeof(tx_buf_)) return 0;
    tx_buf_[tx_len_++] = data;
    return 1;
}
size_t TwoWire::write(const uint8_t *data, size_t qty) {
    size_t n = std::min(qty, sizeof(tx_buf_) - tx_len_);
    memcpy(tx_buf_ + tx_len_, data, n);
    tx_len_ += n;
    return n;
}
uint8_t TwoWire::endTransmission(bool sendStop) {
    (void)sendStop;
    if (!tx_len_) return 0;
    i2c_master_dev_handle_t dev = deviceFor(tx_addr_);
    uint8_t rc = 0;
    if (!dev || i2c_master_transmit(dev, tx_buf_, tx_len_, 100) != ESP_OK) rc = 2;
    tx_len_ = 0;
    return rc;
}
uint8_t TwoWire::requestFrom(uint8_t address, uint8_t qty, uint8_t sendStop) {
    (void)sendStop;
    rx_len_ = rx_pos_ = 0;
    i2c_master_dev_handle_t dev = deviceFor(address);
    if (!dev) return 0;
    size_t want = std::min<size_t>(qty, sizeof(rx_buf_));
    if (i2c_master_receive(dev, rx_buf_, want, 100) == ESP_OK) rx_len_ = want;
    return (uint8_t)rx_len_;
}
size_t TwoWire::readBytes(uint8_t *buf, size_t len) {
    size_t n = 0;
    while (n < len && rx_pos_ < rx_len_) buf[n++] = rx_buf_[rx_pos_++];
    return n;
}
int TwoWire::available() { return (int)(rx_len_ - rx_pos_); }
int TwoWire::read() { return rx_pos_ < rx_len_ ? rx_buf_[rx_pos_++] : -1; }
void TwoWire::flush() { rx_len_ = rx_pos_ = 0; }

TwoWire Wire;
