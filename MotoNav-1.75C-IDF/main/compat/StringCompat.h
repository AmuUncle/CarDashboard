#pragma once
// MotoNav-1.75C-IDF — Arduino String 语义子集（源工程 71 处，集中在协议解析）
// 策略（PLAN-000 §7 风险 2）：按 Arduino WString 的语义实现，不手写"大概差不多"的子集。
// 底层用 std::string，保留 Arduino 的隐式数值构造（String + int 等）与返回值语义。

#include <string>
#include <string_view>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <algorithm>

class String {
public:
    String() = default;
    String(const char *s) : s_(s ? s : "") {}
    String(const std::string &s) : s_(s) {}
    String(const String &s) : s_(s.s_) {}
    String(String &&s) noexcept : s_(std::move(s.s_)) {}
    String(char c) : s_(1, c) {}
    // ESP32 上 long 是 32 位；显式转成 (unsigned) long long，避免两个 numToStr 重载歧义。
    String(unsigned char c, unsigned char base = 10) : s_(numToStr((unsigned long long)c, base)) {}
    String(int n, unsigned char base = 10) : s_(numToStr((long long)n, base)) {}
    String(unsigned int n, unsigned char base = 10) : s_(numToStr((unsigned long long)n, base)) {}
    String(long n, unsigned char base = 10) : s_(numToStr((long long)n, base)) {}
    String(unsigned long n, unsigned char base = 10) : s_(numToStr((unsigned long long)n, base)) {}
    String(long long n, unsigned char base = 10) : s_(numToStr((long long)n, base)) {}
    String(unsigned long long n, unsigned char base = 10) : s_(numToStr((unsigned long long)n, base)) {}
    String(float f, unsigned char decimals = 2) : s_(floatToStr((double)f, decimals)) {}
    String(double f, unsigned char decimals = 2) : s_(floatToStr(f, decimals)) {}

    String &operator=(const String &o) { s_ = o.s_; return *this; }
    String &operator=(String &&o) noexcept { s_ = std::move(o.s_); return *this; }
    String &operator=(const char *p) { s_ = p ? p : ""; return *this; }
    String &operator=(const std::string &o) { s_ = o; return *this; }
    String &operator=(char c) { s_ = std::string(1, c); return *this; }

    const char *c_str() const { return s_.c_str(); }
    unsigned int length() const { return (unsigned int)s_.size(); }
    unsigned int size() const { return (unsigned int)s_.size(); }
    bool isEmpty() const { return s_.empty(); }
    void clear() { s_.clear(); }
    void reserve(unsigned int n) { s_.reserve(n); }
    char charAt(unsigned int i) const { return i < s_.size() ? s_[i] : 0; }
    char operator[](unsigned int i) const { return i < s_.size() ? s_[i] : 0; }
    char &operator[](unsigned int i) { return s_[i]; }
    void setCharAt(unsigned int i, char c) { if (i < s_.size()) s_[i] = c; }
    void remove(unsigned int idx, unsigned int count = 1) {
        if (idx < s_.size()) s_.erase(idx, std::min<size_t>(count, s_.size() - idx));
    }
    void replace(const String &from, const String &to) { replace(from.c_str(), to.c_str()); }
    void replace(const char *from, const char *to) {
        if (!from || !*from) return;
        std::string f(from), t(to ? to : "");
        size_t p = 0;
        while ((p = s_.find(f, p)) != std::string::npos) {
            s_.replace(p, f.size(), t);
            p += t.size();
        }
    }

    String &concat(const String &o) { s_ += o.s_; return *this; }
    String &concat(const char *p) { if (p) s_ += p; return *this; }
    // AppleMediaClient.h:167 的 concat(data, size) —— 只拼前 n 字节（可能非 NUL 结尾）
    String &concat(const char *p, size_t n) { if (p && n) s_.append(p, n); return *this; }
    void toCharArray(char *buf, size_t len) const {   // WeatherPage.h:107,213
        if (!buf || !len) return;
        size_t n = s_.size(); if (n >= len) n = len - 1;
        memcpy(buf, s_.c_str(), n); buf[n] = '\0';
    }
    String &concat(char c) { s_ += c; return *this; }
    String &operator+=(const String &o) { return concat(o); }
    String &operator+=(const char *p) { return concat(p); }
    String &operator+=(char c) { return concat(c); }
    String &operator+=(int n) { return concat(String(n)); }
    String &operator+=(unsigned int n) { return concat(String(n)); }
    String &operator+=(long n) { return concat(String(n)); }
    String &operator+=(unsigned long n) { return concat(String(n)); }
    String &operator+=(float f) { return concat(String(f)); }
    String &operator+=(double f) { return concat(String(f)); }

    bool equals(const String &o) const { return s_ == o.s_; }
    bool equals(const char *p) const { return s_ == (p ? p : ""); }
    bool operator==(const String &o) const { return s_ == o.s_; }
    bool operator==(const char *p) const { return s_ == (p ? p : ""); }
    bool operator!=(const String &o) const { return s_ != o.s_; }
    bool operator!=(const char *p) const { return s_ != (p ? p : ""); }
    bool operator<(const String &o) const { return s_ < o.s_; }
    int compareTo(const String &o) const { return s_.compare(o.s_); }

    bool startsWith(const String &prefix) const { return startsWith(prefix.c_str()); }
    bool startsWith(const char *prefix) const {
        if (!prefix) return false;
        size_t n = strlen(prefix);
        return s_.size() >= n && s_.compare(0, n, prefix) == 0;
    }
    bool startsWith(const String &prefix, unsigned int offset) const { return startsWith(prefix.c_str(), offset); }
    bool startsWith(const char *prefix, unsigned int offset) const {
        if (!prefix || offset > s_.size()) return false;
        size_t n = strlen(prefix);
        return s_.size() - offset >= n && s_.compare(offset, n, prefix) == 0;
    }
    bool endsWith(const String &suffix) const { return endsWith(suffix.c_str()); }
    bool endsWith(const char *suffix) const {
        if (!suffix) return false;
        size_t n = strlen(suffix);
        return s_.size() >= n && s_.compare(s_.size() - n, n, suffix) == 0;
    }

    int indexOf(char c) const { return indexOf(c, 0); }
    int indexOf(char c, unsigned int from) const {
        size_t p = s_.find(c, from);
        return p == std::string::npos ? -1 : (int)p;
    }
    int indexOf(const String &sub) const { return indexOf(sub.c_str(), 0); }
    int indexOf(const char *sub) const { return indexOf(sub, 0); }
    int indexOf(const String &sub, unsigned int from) const { return indexOf(sub.c_str(), from); }
    int indexOf(const char *sub, unsigned int from) const {
        if (!sub || !*sub) return from <= s_.size() ? (int)from : -1;
        size_t p = s_.find(sub, from);
        return p == std::string::npos ? -1 : (int)p;
    }
    int lastIndexOf(char c) const {
        size_t p = s_.rfind(c);
        return p == std::string::npos ? -1 : (int)p;
    }
    int lastIndexOf(const String &sub) const {
        size_t p = s_.rfind(sub.s_);
        return p == std::string::npos ? -1 : (int)p;
    }

    String substring(unsigned int from) const {
        return from >= s_.size() ? String() : String(s_.substr(from));
    }
    String substring(unsigned int from, unsigned int to) const {
        if (from >= s_.size()) return String();
        if (to < from) to = from;
        return String(s_.substr(from, std::min<size_t>(to - from, s_.size() - from)));
    }
    void trim() {
        size_t a = 0, b = s_.size();
        while (a < b && isspace((unsigned char)s_[a])) ++a;
        while (b > a && isspace((unsigned char)s_[b - 1])) --b;
        s_ = s_.substr(a, b - a);
    }
    void toLowerCase() { for (char &c : s_) c = (char)tolower((unsigned char)c); }
    void toUpperCase() { for (char &c : s_) c = (char)toupper((unsigned char)c); }
    long toInt() const { return strtol(s_.c_str(), nullptr, 10); }
    double toDouble() const { return strtod(s_.c_str(), nullptr); }
    float toFloat() const { return (float)toDouble(); }
    unsigned long toUInt() const { return strtoul(s_.c_str(), nullptr, 10); }

    size_t write(uint8_t c) { s_ += (char)c; return 1; }
    size_t write(const uint8_t *buf, size_t n) { if (buf) s_.append((const char *)buf, n); return n; }
    size_t print(const char *p) { if (p) s_ += p; return p ? strlen(p) : 0; }
    size_t println(const char *p) { size_t n = print(p); s_ += '\n'; return n + 1; }

    const std::string &str() const { return s_; }

private:
    std::string s_;
    static std::string numToStr(long long v, unsigned char base) {
        char buf[36];
        const char *fmt = base == 16 ? "%llX" : base == 2 ? "" : "%lld";
        if (base == 2) {
            std::string out;
            unsigned long long u = (unsigned long long)v;
            if (!u) return "0";
            while (u) { out.insert(out.begin(), (u & 1) ? '1' : '0'); u >>= 1; }
            return out;
        }
        snprintf(buf, sizeof(buf), fmt, v);
        return std::string(buf);
    }
    static std::string numToStr(unsigned long long v, unsigned char base) {
        char buf[36];
        if (base == 16) { snprintf(buf, sizeof(buf), "%llX", v); return std::string(buf); }
        if (base == 2) {
            std::string out;
            if (!v) return "0";
            while (v) { out.insert(out.begin(), (v & 1) ? '1' : '0'); v >>= 1; }
            return out;
        }
        snprintf(buf, sizeof(buf), "%llu", v);
        return std::string(buf);
    }
    static std::string floatToStr(double v, unsigned char decimals) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.*f", (int)decimals, v);
        return std::string(buf);
    }
};

// ---- 与 Arduino 一样的隐式数值拼接 ----
inline String operator+(const String &a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, const char *b) { String r(a); r += b; return r; }
inline String operator+(const char *a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, char b) { String r(a); r += b; return r; }
inline String operator+(char a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, int b) { String r(a); r += b; return r; }
inline String operator+(int a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, unsigned int b) { String r(a); r += b; return r; }
inline String operator+(unsigned int a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, long b) { String r(a); r += b; return r; }
inline String operator+(long a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, unsigned long b) { String r(a); r += b; return r; }
inline String operator+(unsigned long a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, float b) { String r(a); r += b; return r; }
inline String operator+(float a, const String &b) { String r(a); r += b; return r; }
inline String operator+(const String &a, double b) { String r(a); r += b; return r; }
inline String operator+(double a, const String &b) { String r(a); r += b; return r; }
