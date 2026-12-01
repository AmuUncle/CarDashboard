// Preferences → nvs 垫片：namespace 保持 "motonav"，19 个 key 原样读写（PLAN-000 §4.4）。
// nvs API 用法与 HaloWatch-IDF/halo_prefs.h 一致。
#include "PrefsCompat.h"
#include <cstring>
#include "esp_err.h"

bool Preferences::begin(const char *ns, bool readOnly) {
    if (open_) end();
    nvs_open_mode_t mode = readOnly ? NVS_READONLY : NVS_READWRITE;
    open_ = nvs_open(ns, mode, &h_) == ESP_OK;
    return open_;
}
void Preferences::end() {
    if (open_) { nvs_close(h_); open_ = false; h_ = 0; }
}
bool Preferences::clear() { return open_ && nvs_erase_all(h_) == ESP_OK && commit(); }
bool Preferences::remove(const char *key) { return open_ && nvs_erase_key(h_, key) == ESP_OK && commit(); }
size_t Preferences::freeEntries() {
    nvs_stats_t st;
    if (!open_ || nvs_get_stats(nullptr, &st) != ESP_OK) return 0;
    return st.free_entries;
}

int32_t Preferences::getInt(const char *key, int32_t def) {
    int32_t v = def;
    if (open_) nvs_get_i32(h_, key, &v);
    return v;
}
uint32_t Preferences::getUInt(const char *key, uint32_t def) {
    uint32_t v = def;
    if (open_) nvs_get_u32(h_, key, &v);
    return v;
}
bool Preferences::getBool(const char *key, bool def) {
    uint8_t v = def ? 1 : 0;
    if (open_) nvs_get_u8(h_, key, &v);
    return v != 0;
}
size_t Preferences::getString(const char *key, char *value, size_t maxLen) {
    if (!open_ || !value || !maxLen) return 0;
    size_t len = maxLen;
    if (nvs_get_str(h_, key, value, &len) != ESP_OK) { value[0] = 0; return 0; }
    return len;
}
String Preferences::getString(const char *key, const String &def) {
    if (!open_) return def;
    size_t len = 0;
    if (nvs_get_str(h_, key, nullptr, &len) != ESP_OK || !len) return def;
    char *buf = (char *)malloc(len);
    if (!buf) return def;
    if (nvs_get_str(h_, key, buf, &len) != ESP_OK) { free(buf); return def; }
    String out(buf);
    free(buf);
    return out;
}
size_t Preferences::getBytes(const char *key, void *buf, size_t maxLen) {
    if (!open_ || !buf) return 0;
    size_t len = maxLen;
    if (nvs_get_blob(h_, key, buf, &len) != ESP_OK) return 0;
    return len;
}
size_t Preferences::getBytesLength(const char *key) {
    if (!open_) return 0;
    size_t len = 0;
    if (nvs_get_blob(h_, key, nullptr, &len) != ESP_OK) return 0;
    return len;
}
float Preferences::getFloat(const char *key, float def) {
    float v = def;
    size_t len = sizeof(v);
    if (open_ && nvs_get_blob(h_, key, &v, &len) != ESP_OK) v = def;
    return v;
}

size_t Preferences::putInt(const char *key, int32_t v) {
    if (!open_ || nvs_set_i32(h_, key, v) != ESP_OK || !commit()) return 0;
    return sizeof(v);
}
size_t Preferences::putUInt(const char *key, uint32_t v) {
    if (!open_ || nvs_set_u32(h_, key, v) != ESP_OK || !commit()) return 0;
    return sizeof(v);
}
size_t Preferences::putBool(const char *key, bool v) {
    uint8_t b = v ? 1 : 0;
    if (!open_ || nvs_set_u8(h_, key, b) != ESP_OK || !commit()) return 0;
    return sizeof(b);
}
size_t Preferences::putString(const char *key, const char *v) {
    if (!open_ || !v || nvs_set_str(h_, key, v) != ESP_OK || !commit()) return 0;
    return strlen(v) + 1;
}
size_t Preferences::putBytes(const char *key, const void *buf, size_t len) {
    if (!open_ || !buf || nvs_set_blob(h_, key, buf, len) != ESP_OK || !commit()) return 0;
    return len;
}
size_t Preferences::putFloat(const char *key, float v) {
    if (!open_ || nvs_set_blob(h_, key, &v, sizeof(v)) != ESP_OK || !commit()) return 0;
    return sizeof(v);
}
bool Preferences::isKey(const char *key) {
    if (!open_) return false;
    nvs_type_t t;
    return nvs_find_key(h_, key, &t) == ESP_OK;
}

Preferences Prefs;
