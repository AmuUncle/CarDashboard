#pragma once
// Preferences 兼容层：namespace / key 全部不变（PLAN-000 §1 硬约束第 3 条）。
// 实现参照 HaloWatch-IDF/components/halowatch/src/halo_prefs.h（IDF nvs 替代 Arduino Preferences）。
#include <stdint.h>
#include <stddef.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "StringCompat.h"

class Preferences {
public:
    bool begin(const char *ns, bool readOnly = false);
    void end();
    bool clear();
    bool remove(const char *key);
    size_t freeEntries();

    int32_t getInt(const char *key, int32_t def = 0);
    uint32_t getUInt(const char *key, uint32_t def = 0);
    bool getBool(const char *key, bool def = false);
    String getString(const char *key, const String &def = String());
    size_t getString(const char *key, char *value, size_t maxLen);
    size_t getBytes(const char *key, void *buf, size_t maxLen);
    size_t getBytesLength(const char *key);   // DeviceInstruments.h:128
    float getFloat(const char *key, float def = 0.0f);

    size_t putInt(const char *key, int32_t v);
    size_t putUInt(const char *key, uint32_t v);
    size_t putBool(const char *key, bool v);
    size_t putString(const char *key, const char *v);
    size_t putString(const char *key, const String &v) { return putString(key, v.c_str()); }
    size_t putBytes(const char *key, const void *buf, size_t len);
    size_t putFloat(const char *key, float v);
    bool isKey(const char *key);

private:
    nvs_handle_t h_ = 0;
    bool open_ = false;
    bool commit() { return open_ && nvs_commit(h_) == ESP_OK; }
};

extern Preferences Prefs;  // 源工程用的是局部 `Preferences pr;`，此处仅备全局单例
