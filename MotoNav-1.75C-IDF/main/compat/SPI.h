#pragma once
// Arduino SPI.h 垫片（P2-B）——SensorLib.h:34 ARDUINO 分支无条件 include。
// 源工程显示走 GFX 自建 QSPI（不经 SPIClass），本垫片只满足 SensorLib 的 SPI 模板签名编译，
// 不承载真实传输（业务 IMU/Touch/PMU 全是 I2C）。
#include <stdint.h>
#include <stddef.h>
#include "ArduinoCompat.h"

// SPISettings / SPIParam（SensorCommBase.hpp:185-205 + SensorCommArduino_SPI.hpp:188-203）
class SPISettings {
public:
    SPISettings(uint32_t clock = 4000000, int bitOrder = 0, int dataMode = 0)
        : clock_(clock), order_(bitOrder), mode_(dataMode) {}
    uint32_t clock() const { return clock_; }
    int bitOrder() const { return order_; }
    int dataMode() const { return mode_; }
private:
    uint32_t clock_;
    int order_, mode_;
};
class SPIParam;  // 完整定义在 SensorCommBase.hpp（它自己 include 本头后立即定义）

class SPIClass {
public:
    SPIClass() {}
    void begin() {}
    void end() {}
    void beginTransaction(const SPISettings &s) { (void)s; }
    void beginTransaction(uint32_t clock = 0) { (void)clock; }
    void endTransaction() {}
    uint8_t transfer(uint8_t data) { (void)data; return 0; }
    void transferBytes(const uint8_t *tx, uint8_t *rx, size_t len) { (void)tx; (void)rx; (void)len; }
    void writeBytes(const uint8_t *data, size_t len) { (void)data; (void)len; }
    void setClock(uint32_t hz) { (void)hz; }
    void setPins(int sck, int miso, int mosi, int ss) { (void)sck; (void)miso; (void)mosi; (void)ss; }
    void setMOSI(uint8_t p) { (void)p; }
    void setMISO(uint8_t p) { (void)p; }
    void setSCK(uint8_t p) { (void)p; }
    void setSCLK(uint8_t p) { (void)p; }
    void setRX(uint8_t p) { (void)p; }
    void setTX(uint8_t p) { (void)p; }
};

extern SPIClass SPI;
