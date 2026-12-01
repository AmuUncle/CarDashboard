#pragma once
// Serial 兼容层：USB-Serial-JTAG 裸驱动，二进制流不过 printf/VFS。
// 实现照抄 HaloWatch-IDF/components/halo/src/halo_core.cpp 的 hc_* 全套
// （PLAN-000 §4.5 / §9 第 7 项：串口调试链完整保留）。
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "StringCompat.h"
#include "Print.h"   // Stream 基类（SensorWireHelper.h:40 的 Stream& serial 绑定）

class SerialCompat : public Stream {
public:
    void begin(uint32_t baud = 115200);
    void end();
    void setTxTimeoutMs(int ms);
    void setTxBufferSize(size_t n);
    using Print::write;   // 避免隐藏基类 write(const uint8_t*, size_t)（overloaded-virtual）
    size_t write(const void *buf, size_t len);
    size_t write(uint8_t c) override;
    size_t print(const char *s);
    size_t print(const String &s);
    size_t print(int v);
    size_t print(unsigned int v);
    size_t print(long v);
    size_t print(unsigned long v);
    size_t print(double v, int digits = 2);
    size_t print(int v, int base) { return Stream::print(v, base); }  // SensorWireHelper.cpp:69 print(i, HEX)
    size_t println();
    size_t println(const char *s);
    size_t println(const String &s);
    size_t println(int v);
    int printf(const char *fmt, ...);
    int available() override;
    int read() override;
    int peek() override { return -1; }
    void flush();
};

extern SerialCompat Serial;

// 与 HaloWatch-IDF 一致的裸函数，便于后续直接搬 hc_* 风格的调试协议
void hc_uart_init(uint32_t baud);
void hc_tx_timeout(int ms);
size_t hc_write(const void *buf, size_t len);
void hc_flush();
void hc_puts(const char *s);
void hc_putln(const char *s);
void hc_printf(const char *fmt, ...);
int hc_available();
int hc_read();
