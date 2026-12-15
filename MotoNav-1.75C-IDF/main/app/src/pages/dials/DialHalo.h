#pragma once
// PLAN-081 / T-128：TeslaDial Halo 光环速度表盘（精简版）。
// 只保留车速数字 + 光环 + 指针 + 红弧；无姿态/挡位/电量/续航。
// 底板 cold/guide 由 tools/halo_bake 在 PC 上预烘焙（相机 set(0,0) 固定），
// 运行时不做任何 3D 计算：整行 memcpy cold + 按车速扇形查色表上色。
// 单编译单元：本头由 HomePage.h 在全局量之后 include，仅编译一次。
#include <cmath>
#include <cstring>
#include "../../../resources/halo_plate.h"

namespace DialHalo {
namespace {
constexpr int side = 466, half = 233;
constexpr float rad = .01745329252f;
constexpr float start = -121.f, sweep = 242.f;
constexpr float rim = 218.f;
constexpr float camK = 1.05f;                 // Lens::set(0,0) 的 k = scale*fit，fit=1
constexpr float camAz = 1.f / 1050.f;         // nz/f，tilt=0 时 nz=1

struct Vec { float x, y; };
struct Affine { Vec origin, u, v; Vec at(float a, float b) const { return {origin.x + u.x * a + v.x * b, origin.y + u.y * a + v.y * b}; } };
struct Knot { uint8_t x, y; };
struct Glyph { char code; uint8_t width; uint16_t start, count; };
struct Colors { uint16_t guide, redline; };

#include "halo_tables.inc"   // strokes / glyphs / hues / falloff

inline float unitf(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
inline int imax(int a, int b) { return a > b ? a : b; }
inline int imin(int a, int b) { return a < b ? a : b; }
inline Vec polar(float a) { return {sinf(a * rad), -cosf(a * rad)}; }
inline Vec turn(Vec v, Vec r) { return {-v.x * r.y - v.y * r.x, v.x * r.x - v.y * r.y}; }
inline float glow(float x) {
    float n = fabsf(x) * 64;
    if (n >= 192) return 0;
    int k = (int)n;
    return (falloff[k] + (falloff[k + 1] - falloff[k]) * (n - k)) * (1.f / 255);
}
inline uint16_t rgb565(int r, int g, int b) {
    return (uint16_t)(((r & 248) << 8) | ((g & 252) << 3) | (b >> 3));
}
inline uint16_t hx(uint32_t c) { return rgb565((c >> 16) & 255, (c >> 8) & 255, c & 255); }
struct Tint {
    int r, g, b;
    explicit Tint(int h) {
        auto ch = [](int x) { int v = (abs(x % 360 - 180) - 60) * 255 / 60; return v < 0 ? 0 : v > 255 ? 255 : v; };
        h = (h % 360 + 360) % 360;
        r = ch(h); g = ch(h + 240); b = ch(h + 120);
    }
    uint16_t at(int l) const { return rgb565(r * l / 255, g * l / 255, b * l / 255); }
};

// 固定相机：Lens::set(0,0) → yaw=pitch=0, sy=sp=0, cy=cp=1, ox=oy=0。
inline float recip(float z) { return 1.f / (1.f - camAz * z); }
inline Vec point(Vec p, float z = 0) {
    float w = camK * recip(z);
    return {half + p.x * w, half + p.y * w};
}
inline Affine local(Vec p, float z) {
    Vec o = point(p, z);
    float r = recip(z);
    return {o, {camK * r, 0.f}, {0.f, camK * r}};
}

inline uint16_t blend565c(uint16_t a, uint16_t b, unsigned t) {
    constexpr uint32_t mask = 0x07e0f81fu;
    uint32_t x = (uint32_t(a) * 0x10001u) & mask, y = (uint32_t(b) * 0x10001u) & mask;
    uint32_t z = ((x * (32 - t) + y * t) >> 5) & mask;
    return (uint16_t)(z | (z >> 16));
}

// 矢量叠层：与 TeslaDial Ink 同一套笔画字模，画在帧缓冲上。
struct Ink {
    uint16_t *dst;
    int stride;
    Ink(uint16_t *d, int s) : dst(d), stride(s) {}

    void line(Vec a, Vec b, float width, uint16_t color, int opacity = 32) const {
        float r = (width + 1) * .5f;
        stroke(a, b, width, color, opacity);
    }
    void stroke(Vec a, Vec b, float width, uint16_t color, int opacity) const {
        Vec delta{b.x - a.x, b.y - a.y};
        float len2 = delta.x * delta.x + delta.y * delta.y;
        if (len2 > 144) {
            Vec mid{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
            stroke(a, mid, width, color, opacity);
            stroke(mid, b, width, color, opacity);
            return;
        }
        float r = (width + 1) * .5f;
        int x0 = imax(0, (int)fminf(a.x, b.x) - r), x1 = imin(side - 1, (int)fmaxf(a.x, b.x) + r);
        int y0 = imax(0, (int)fminf(a.y, b.y) - r), y1 = imin(side - 1, (int)fmaxf(a.y, b.y) + r);
        float scale = opacity / fmaxf(1.f, width);
        float weight = len2 > 1e-6f ? scale / len2 : 0;
        float peak = r * r * scale;
        float dx0 = x0 + .5f - a.x;
        for (int y = y0; y <= y1; ++y) {
            float dy = y + .5f - a.y;
            float dot = dx0 * delta.x + dy * delta.y;
            float cross = dx0 * delta.y - dy * delta.x;
            uint16_t *row = dst + y * stride;
            for (int x = x0; x <= x1; ++x, dot += delta.x, cross += delta.y) {
                float coverage;
                if (dot > 0 && dot < len2) coverage = peak - cross * cross * weight;
                else {
                    Vec e = dot <= 0 ? a : b;
                    float ex = x + .5f - e.x, ey = y + .5f - e.y;
                    coverage = peak - (ex * ex + ey * ey) * scale;
                }
                if (coverage < .5f) continue;
                int alpha = imin(opacity, (int)(coverage + .5f));
                row[x] = alpha == 32 ? color : blend565c(row[x], color, (unsigned)alpha);
            }
        }
    }
    void arc(float r, float a, float b, float z, float width, uint16_t color, int opacity = 32) const {
        if (a == b) return;
        int n = 1 + (int)ceilf(fabsf(b - a) / 2.5f);  // 与原版 Ink::arc 一致
        Vec d = polar(a), rot = polar((b - a) / n);
        Vec prev = point({d.x * r, d.y * r}, z);
        for (int i = 0; i < n; ++i) {
            d = turn(d, rot);
            Vec next = point({d.x * r, d.y * r}, z);
            line(prev, next, width, color, opacity);
            prev = next;
        }
    }
    static const Glyph &glyph(char c) {
        if (c >= '0' && c <= '9') return glyphs[c - '0'];
        for (auto &g : glyphs) if (g.code == c) return g;
        return glyphs[17];
    }
    static char *number(char *s, int value) {
        if (value < 0) { *s++ = '-'; *s = 0; return s; }
        value = value > 9999 ? 9999 : value;
        for (int p = 1000; p > 0; p /= 10)
            if (value >= p || p == 1) *s++ = char('0' + value / p % 10);
        *s = 0;
        return s;
    }
    void write(const char *str, Affine loc, float y, float h, float w, float pen, uint16_t color) const {
        float x = 5.8f;
        for (auto p = str; *p; ++p) x -= glyph(*p).width + 5.8f;
        x *= .5f;
        Vec origin = loc.at(0, y);
        Vec u{loc.u.x * (w * h / 44), loc.u.y * (w * h / 44)};
        Vec v{loc.v.x * (h / 44), loc.v.y * (h / 44)};
        float width = fmaxf(1.f, h * (pen / 44) * camK);
        for (auto p = str; *p; ++p) {
            const auto &g = glyph(*p);
            Vec prev{}; bool join = false;
            for (int i = 0; i < g.count; ++i) {
                Knot pt = strokes[g.start + i];
                if (pt.x == 255) { join = false; continue; }
                Vec next{origin.x + u.x * (x + pt.x * .25f) + v.x * (pt.y * .25f - 22),
                         origin.y + u.y * (x + pt.x * .25f) + v.y * (pt.y * .25f - 22)};
                if (join) line(prev, next, width, color);
                join = true; prev = next;
            }
            x += g.width + 5.8f;
        }
    }
    void needle(float angle) const {
        Vec d = polar(angle);
        line(point({d.x * 81.7f, d.y * 81.7f}, 12), point({d.x * 213.4f, d.y * 213.4f}), 1.12f, 0xffff);
    }
    void speedText(int speed) const {
        char text[10];
        number(text, speed);
        write(text, local({0, 0}, 12), -14.1f, 50, 1.015f, 5.95f, 0xffff);
    }
};

// 色表：随车速色相重算（2048 项，仅在色相 key 变化时）。
uint16_t colorLut[2048] = {};
int lastHueKey = -1;
void ensurePalette(int speed) {
    int h = hues[speed].guide;  // 整数索引，speed 已钳到 0..240（与原版一致）
    if (h == lastHueKey) return;
    lastHueKey = h;
    Tint tint(h);
    for (int i = 0; i < 2048; ++i) {
        int base = (i & 63) * 4;
        int energy = (i >> 6) * 8 - base;
        if (energy < 0) energy = 0;
        colorLut[i] = rgb565(base + (tint.r * energy >> 8),
                             base + (tint.g * energy >> 8),
                             base + (tint.b * energy >> 8));
    }
}
} // namespace

// 主绘制：整帧覆盖，不走局部擦除。
// speed: 车速 km/h，-1/无效由调用方传 0；内部钳到 0..240。
void draw(int speed) {
    uint16_t *fb = gfx->getFramebuffer();
    if (!fb) return;
    if (speed < 0) speed = 0;
    if (speed > 240) speed = 240;
    ensurePalette(speed);

    const float angle = start + sweep * unitf(speed / 240.f);
    const float slope = tanf(angle * rad), stop = tanf(start * rad);
    const uint16_t *cold = HaloPlate::coldPlate;
    const uint16_t *guide = HaloPlate::guidePlate;

    for (int y = 0; y < side; ++y) {
        uint16_t *out = fb + y * side;
        const uint16_t *src = guide + y * side;
        memcpy(out, cold + y * side, side * sizeof(uint16_t));   // 铺暗底（整行覆盖）
        if (angle <= start) continue;
        const float v = half - y - .5f;
        auto cross = [&](float t) -> int {
            float c = half + v * t;
            return (int)(c < 0 ? 0 : c > side ? side : c);
        };
        const int16_t *q = HaloPlate::arcChords + y * 4;
        auto light = [&](int left, int right) {
            auto paint = [&](int f, int e) {
                for (int x = f; x < e; ++x) out[x] = colorLut[src[x]];
            };
            paint(imax(left, q[0]), imin(right, q[2]));   // [left,q.l] ∩ [right,q.a]
            paint(imax(left, q[3]), imin(right, q[1]));   // [left,q.b] ∩ [right,q.r]
        };
        if (v > 0) {
            if (angle > -90) light(0, angle >= 90 ? side : cross(slope));
        } else {
            light(angle < -90 ? cross(slope) : 0, cross(stop));
            if (angle > 90) light(cross(slope), side);
        }
    }

    Ink ink(fb, side);
    if (angle > start) ink.arc(rim, 78.5f, 120.f, 0, 5.1f * camK, hx(0xff3030));  // 红弧
    ink.needle(angle);       // 指针
    ink.speedText(speed);    // 车速数字

    // 车速数字下方的单位标签。矢量字模表（halo_tables.inc）没有 h 与 / 的字形，
    // 故走 GFX 内置位图字体——它写的就是上面这块 framebuffer，与 retained 合成共用同一缓冲。
    // 数字字形占 y≈191~245（中心≈218），标签放 y=258，字号 2（8px×2=16px 高），居中。
    static const char unit[] = "km/h";
    constexpr int unitSize = 2;
    gfx->setTextSize(unitSize);
    gfx->setTextColor(0xC618);                                    // 浅灰白，弱化、不抢主数字
    gfx->setCursor(half - (int)(sizeof(unit) - 1) * 6 * unitSize / 2, 258);
    gfx->print(unit);

    // 底部缺口放校时时间；homeClockTime 由 HomePage.h 全局持有（已校时 "HH:MM"，未校时 format() 写 "--:--"）。
    // 与单位同色系但更弱，避免抢主数字；缺口中央 y=385。
    const bool clockOk = homeClockTime[0] != 0 && strcmp(homeClockTime, "--:--") != 0;
    const char *clockText = clockOk ? homeClockTime : "--:--";
    constexpr int clockSize = 3;
    gfx->setTextSize(clockSize);
    gfx->setTextColor(clockOk ? 0xC618 : 0x6B4D);               // 未校时用更暗的灰占位
    gfx->setCursor(half - (int)strlen(clockText) * 6 * clockSize / 2, 385);
    gfx->print(clockText);
}

} // namespace DialHalo
