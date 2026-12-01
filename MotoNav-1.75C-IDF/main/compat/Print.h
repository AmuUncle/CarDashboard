#pragma once
// Print 垫片 —— Arduino_GFX.h:10 无条件 #include <Print.h>（class Arduino_GFX : public Print）。
// 语义照抄 arduino-esp32 core 3.3.12 的 Print 类（Print.h/printNumber/printFloat 的行为面），
// 只覆盖本工程实际用到的面：业务 2 处 gfx->print(String)；库内 printCenterText 三重载。
// 纯 IDF 环境下 PROGMEM 数据可直接解引用（Arduino_GFX.h:185-197 的 pgm_read_* 兜底同语义），
// 故 __FlashStringHelper 字符串按 const char* 处理。
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <math.h>
#include "StringCompat.h"

class __FlashStringHelper;

class Print {
public:
    virtual ~Print() {}
    virtual size_t write(uint8_t) = 0;

    size_t write(const char *s) { return s ? write((const uint8_t *)s, strlen(s)) : 0; }
    virtual size_t write(const uint8_t *buf, size_t size) {
        size_t n = 0;
        while (size--) { if (write(*buf++)) n++; else break; }
        return n;
    }

    // print 家族（int 值按字符逐个 write，Arduino 语义）
    size_t print(const String &s) { return write(s.c_str()); }
    size_t print(const char *s) { return write(s); }
    size_t print(char c) { return write((uint8_t)c); }
    size_t print(const __FlashStringHelper *s);
    size_t print(unsigned char n, int base = 10) { return printNumber((unsigned long)n, base); }
    size_t print(int n, int base = 10) { return (base == 10) ? printNumber((n < 0) ? (unsigned long)(-(long)n) : (unsigned long)n, 10) + ((n < 0) ? write('-') : 0) : printNumber((unsigned long)n, base); }
    size_t print(unsigned int n, int base = 10) { return printNumber((unsigned long)n, base); }
    size_t print(long n, int base = 10) { return (base == 10) ? printNumber((n < 0) ? (unsigned long)(-n) : (unsigned long)n, 10) + ((n < 0) ? write('-') : 0) : printNumber((unsigned long)n, base); }
    size_t print(unsigned long n, int base = 10) { return printNumber(n, base); }
    size_t print(long long n, int base = 10) { return (base == 10) ? printNumber((n < 0) ? (unsigned long long)(-n) : (unsigned long long)n, 10) + ((n < 0) ? write('-') : 0) : printNumber((unsigned long long)n, base); }
    size_t print(unsigned long long n, int base = 10) { return printNumber(n, base); }
    size_t print(double n, int digits = 2) { return printFloat(n, digits); }
    // SensorLibLog 用 Stream::printf（arduino-esp32 Stream 继承 Print 后由 Print 提供）
    int printf(const char *fmt, ...) {
        char buf[256];
        va_list ap; va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        if (n > 0) write((const uint8_t *)buf, (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1);
        return n;
    }

    // Arduino Print::println() 只发 '\n'，不是 CRLF。GFX 文本会把它当换行；
    // 发 '\r' 会在圆屏上多画一个可见字符（源工程 Arduino 构建无此字节）。
    size_t println() { return write((uint8_t)'\n'); }
    size_t println(const String &s) { return print(s) + println(); }
    size_t println(const char *s) { return print(s) + println(); }
    size_t println(char c) { return print(c) + println(); }
    size_t println(const __FlashStringHelper *s) { return print(s) + println(); }
    size_t println(unsigned char n, int base = 10) { return print(n, base) + println(); }
    size_t println(int n, int base = 10) { return print(n, base) + println(); }
    size_t println(unsigned int n, int base = 10) { return print(n, base) + println(); }
    size_t println(long n, int base = 10) { return print(n, base) + println(); }
    size_t println(unsigned long n, int base = 10) { return print(n, base) + println(); }
    size_t println(long long n, int base = 10) { return print(n, base) + println(); }
    size_t println(unsigned long long n, int base = 10) { return print(n, base) + println(); }
    size_t println(double n, int digits = 2) { return print(n, digits) + println(); }

protected:
    // 照抄 Arduino Print::printNumber / writeDigit（core 3.3.12 语义）
    size_t printNumber(unsigned long long n, uint8_t base) {
        char buf[8 * sizeof(unsigned long long) + 1];
        char *str = &buf[sizeof(buf) - 1];
        *str = '\0';
        if (base < 2) base = 10;
        do {
            char c = (char)(n % base);
            n /= base;
            *--str = (c < 10) ? (char)(c + '0') : (char)(c + 'A' - 10);
        } while (n);
        return write(str);
    }
    size_t printFloat(double number, uint8_t digits) {
        size_t n = 0;
        if (isnan(number)) return print("nan");
        if (isinf(number)) return print("inf");
        if (number > 4294967040.0) return print("ovf");
        if (number < -4294967040.0) return print("ovf");
        if (number < 0.0) { n += print('-'); number = -number; }
        double rounding = 0.5;
        for (uint8_t i = 0; i < digits; ++i) rounding /= 10.0;
        number += rounding;
        unsigned long int_part = (unsigned long)number;
        double remainder = number - (double)int_part;
        n += printNumber(int_part, 10);
        if (digits > 0) {
            n += print('.');
            while (digits-- > 0) {
                remainder *= 10.0;
                unsigned int toPrint = (unsigned int)remainder;
                n += printNumber(toPrint, 10);
                remainder -= toPrint;
            }
        }
        return n;
    }
};

// __FlashStringHelper 字符串：ESP32 上 F() 数据就在可直读的 rodata（同 pgm_read 兜底语义）
inline size_t Print::print(const __FlashStringHelper *s) {
    return write(reinterpret_cast<const char *>(s));
}

// Stream 垫片 —— SensorLib SensorWireHelper.h:40 用 Stream& 接收 Serial（ARDUINO 分支）
// Arduino Stream : Print，只加 available/read/peek；SerialCompat 自己的实现已覆盖这些方法。
class Stream : public Print {
public:
    virtual int available() = 0;
    virtual int read() = 0;
    virtual int peek() { return -1; }
};
