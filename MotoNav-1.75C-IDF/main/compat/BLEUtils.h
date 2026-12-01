#pragma once
// Arduino BLEUtils.h 垫片 —— BLEUUID（P2-A）
// 业务用法：BLEUUID("6e400001-...")、BLEUUID((uint16_t)0x1812)、BLEUUID((uint16_t)0x2A50)
// 只做「标识载体」：意图由 createService/createCharacteristic 按字符串/16位匹配预定义特征；
// 真正的字节序由 ble_nimble_core.cpp 的 BLE_UUID128_INIT 生成（照抄源工程 UUID 字节）。
#include <stdint.h>
#include <string.h>
#include "StringCompat.h"

class BLEUUID {
public:
    BLEUUID() : has128_(false), u16_(0) { str128_[0] = '\0'; }
    BLEUUID(uint16_t u16) : has128_(false), u16_(u16) { str128_[0] = '\0'; }
    BLEUUID(const char *s) : has128_(true), u16_(0) {
        str128_[0] = '\0';
        if (s) { size_t n = strlen(s); if (n >= sizeof(str128_)) n = sizeof(str128_) - 1; memcpy(str128_, s, n); str128_[n] = '\0'; }
    }
    BLEUUID(const String &s) : BLEUUID(s.c_str()) {}
    bool is16() const { return !has128_; }
    uint16_t value16() const { return u16_; }
    const char *str() const { return str128_; }

    // 业务在 AppleMediaClient 等对 UUID 做比较时可能用到
    bool operator==(const BLEUUID &o) const {
        if (has128_ != o.has128_) return false;
        return has128_ ? (strcmp(str128_, o.str128_) == 0) : (u16_ == o.u16_);
    }
private:
    bool has128_;
    uint16_t u16_;
    char str128_[40];
};
