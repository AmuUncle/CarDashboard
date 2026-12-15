#include "halo.hpp"
#include "lens.hpp"
#include <a3d/a3d_binner.h>
#if defined(ESP_PLATFORM) || defined(HALO_FAST_LIGHT)
#define HALO_STRIP_LIGHT
#include "light.hpp"
#include "scanline.hpp"
#else
#include <backends/soft/a3d_soft_backend.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <utility>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

namespace dial::halo {
namespace {
constexpr float rad = .01745329252f;
constexpr float half = side * .5f;
constexpr int rimSteps = 96;
#ifdef HALO_STRIP_LIGHT
constexpr int bowlSteps = 48, hubSteps = 48, guideSteps = 48;
#else
constexpr int bowlSteps = 72, hubSteps = 96, guideSteps = 72;
#endif
constexpr float start = -121.f, sweep = 242.f;
constexpr float rim = Lens::rim;
constexpr int tex = 64;
struct Knot {
    uint8_t x, y;
};
struct Glyph {
    char code;
    uint8_t width;
    uint16_t start, count;
};
struct Colors {
    uint16_t guide, redline;
};
#include "tables.inc"
struct Vec {
    float x, y;
    Vec operator+(Vec b) const { return {x + b.x, y + b.y}; }
    Vec operator-(Vec b) const { return {x - b.x, y - b.y}; }
    Vec operator*(float s) const { return {x * s, y * s}; }
};
struct Affine {
    Vec origin, u, v;
    Vec at(float x, float y) const { return origin + u * x + v * y; }
};
inline Vec polar(float a) {
    return {sinf(a * rad), -cosf(a * rad)};
}
inline Vec turn(Vec v, Vec rot) {
    return {-v.x * rot.y - v.y * rot.x, v.x * rot.x - v.y * rot.y};
}
inline float unit(float x) {
    return std::clamp(x, 0.f, 1.f);
}
inline float glow(float x) {
    float n = fabsf(x) * 64;
    if (n >= 192)
        return 0;
    int k = int(n);
    return (falloff[k] + (falloff[k + 1] - falloff[k]) * (n - k)) * (1.f / 255);
}
inline uint16_t rgb(int r, int g, int b) {
    return uint16_t(((r & 248) << 8) | ((g & 252) << 3) | (b >> 3));
}
inline uint16_t hex(uint32_t c) {
    return rgb((c >> 16) & 255, (c >> 8) & 255, c & 255);
}
struct Tint {
    int r, g, b;
    explicit Tint(int h) {
        auto channel = [](int x) { return std::clamp((std::abs(x % 360 - 180) - 60) * 255 / 60, 0, 255); };
        h = (h % 360 + 360) % 360;
        r = channel(h);
        g = channel(h + 240);
        b = channel(h + 120);
    }
    uint16_t at(int l) const { return rgb(r * l / 255, g * l / 255, b * l / 255); }
};

// Positive y is down. The matrix goes to A3D once per frame. The projected
// labels use its local derivatives, including their physical z positions.
struct Camera : Lens {
    Vec center;
    float cs = 1, sn = 0;
    Vec leveled(Vec p) const {
        float x = p.x - half, y = p.y - half;
        return {half + (cs * x - sn * y), half + (sn * x + cs * y)};
    }
    float m[16]{};
    explicit Camera(const Input &in) {
        set(in.tiltX, in.tiltY);
        center = {half + ox, half + oy};
        // Homogeneous scale keeps 1/w strictly inside A3D's 16-bit depth range.
        auto column = [&](int offset, float x, float y, float w) {
            m[offset] = (k * x + (center.x - half + .5f) * w) * (1.5f / half);
            m[offset + 1] = (k * y + (center.y - half + .5f) * w) * (1.5f / half);
            m[offset + 3] = 1.5f * w;
        };
        column(0, cy, -sy * sp, -ax);
        column(4, 0, cp, -ay);
        column(8, -sy, -cy * sp, -az);
        column(12, 0, 0, 1);
        // Rotate clip coordinates about pixel-centre (232.5, 232.5). The
        // half-pixel viewport correction belongs after the rotation.
        if (in.level) {
            cs = cosf(in.level * (.1f * rad));
            sn = sinf(in.level * (.1f * rad));
            for (int i = 0; i < 16; i += 4) {
                float bias = m[i + 3] * (.5f / half);
                float x = m[i] - bias, y = m[i + 1] - bias;
                m[i] = cs * x - sn * y + bias;
                m[i + 1] = sn * x + cs * y + bias;
            }
        }
    }
    float reciprocal(Vec p, float z) const { return 1.f / (1 - ax * p.x - ay * p.y - az * z); }
    Vec point(Vec p, float z = 0) const {
        float w = k * reciprocal(p, z);
        return center + Vec{cy * p.x - sy * z, cp * p.y - sp * (sy * p.x + cy * z)} * w;
    }
    Affine local(Vec p, float z) const {
        Vec o = point(p, z), d = o - center;
        float r = reciprocal(p, z);
        return {o, (Vec{cy * k, -sy * sp * k} + d * ax) * r, (Vec{0, cp * k} + d * ay) * r};
    }
};

struct Row {
    float r, z;
};
constexpr Row bowl[] = {{205, -112}, {220, -75}, {215, -42}, {181, -56}, {97, -86}};
constexpr Row hub[] = {{117, -86}, {112, -72}, {105, -65}, {97, -45}, {88, -14}, {81, 1}, {83, 9}, {81, 11.5f}};
constexpr Row guide[] = {{210, -37.44f}, {202, -39.f}, {181, -46.f}, {142, -59.f}};
constexpr int vertices = bowlSteps * 5 + hubSteps * 8 + 1 + (guideSteps + 1) * 4;
constexpr int faces = bowlSteps * 8 + hubSteps * 15 + guideSteps * 6;
static_assert(faces * 3 < 65536 && vertices < 65536);
// Reserve more of the 64-level texture ramp for the dark chrome.
// The table contains normalized square-root coordinates at texel centres.
inline float ramp(float intensity) {
    return rampUV[std::clamp(int(intensity + .5f), 0, 255)] * (1.f / 65536);
}
inline int light(int code) {
    return (code * code * 255 + 1984) / 3969;
}
struct Mesh {
    float xyz[vertices * 3], uv[vertices * 2];
    uint16_t ix[faces * 3];
    Vec outer[bowlSteps], inner[hubSteps];
    int count = 0, used = 0;
    void vertex(Vec q, float z, float grey, float color) {
        xyz[3 * used] = q.x;
        xyz[3 * used + 1] = q.y;
        xyz[3 * used + 2] = z;
        uv[2 * used] = ramp(grey);
        uv[2 * used + 1] = ramp(color);
        used++;
    }
    void tri(int a, int b, int c) {
        ix[count * 3] = a;
        ix[count * 3 + 1] = b;
        ix[count * 3 + 2] = c;
        count++;
    }
    void band(int a, int b, int c, int d) {
        tri(a, b, c);
        tri(b, d, c);
    }
    template <int N> void rings(Vec (&dirs)[N], int rows, int first, bool close) {
        for (int i = 0; i < N; i++) {
            dirs[i] = polar(-180.f + 360.f * i / N);
            int a = first + i, b = first + (i + 1) % N;
            for (int j = 1; j < rows; j++, a += N, b += N)
                band(a, b, a + N, b + N);
            if (close)
                tri(a, b, first + N * rows);
        }
    }
    Mesh() {
        rings(outer, 5, 0, false);
        rings(inner, 8, 5 * bowlSteps, true);
        const int base = bowlSteps * 5 + hubSteps * 8 + 1;
        for (int i = 0; i < guideSteps; i++)
            for (int j = 0; j < 3; j++) {
                int a = base + i * 4 + j;
                band(a, a + 4, a + 1, a + 5);
            }
    }
    // The two texture coordinates contain cold reflected light and coloured
    // emission. A small palette turns their perspective-correct interpolation
    // into RGB565. All lighting is evaluated per vertex, never per pixel.
    void shape(const Camera &cam, float angle, float power) {
        used = 0;
        const float sy = cam.sy, sp = cam.sp;
        const float gloss = .22f + .78f * glow((sy + .05f) / .32f);
        const float full = unit((angle - 45) / 57);
        for (int j = 0; j < 5; j++) {
            for (int i = 0; i < bowlSteps; i++) {
                Vec d = outer[i];
                float a = i * 360.f / bowlSteps - 180;
                float l = glow((a + 136 - 23 * sy) / 16) * power * gloss;
                float r = glow((a - 130 - 16 * sy) / 15) * full * gloss;
                float shine = glow((a + 68 - 29 * sy) / 12) + glow((a - 63 - 22 * sy) / 13);
                float w = j == 0 ? .1f : j == 1 ? .55f : j == 2 ? .84f : j == 3 ? .98f : 0;
                float color = w * (56 * (l + r) + 13 * power * glow((a - angle) / 15));
                float ma = a + 15 * sy;
                float mark = (ma + 121) * (12.f / 242);
                float glint = fabsf(ma) < 125 ? glow((mark - roundf(mark)) / .16f) : 0;
                float white = w * (4 + 10 * shine + 11 * (l + r)) + (j == 3 ? 11 * glint : 0);
                vertex(d * bowl[j].r, bowl[j].z, white, color);
            }
        }
        for (int j = 0; j < 8; j++) {
            for (int i = 0; i < hubSteps; i++) {
                Vec d = inner[i];
                float a = i * 360.f / hubSteps - 180;
                // Two long soft boxes reflected on the curved wall; the
                // highlights travel across the spindle as the camera moves.
                float az = a - (a < 0 ? -180 : 180) + 34 * sy;
                float at = 52 + 12 * sp + (j - 3) * 2;
                float left = glow((az - at) / 12), right = glow((az + at) / 14);
                float stripe = glow((az - at) / 4) + .75f * glow((az + at) / 5);
                // Acceleration exposes the opposite wall. Let its reflection
                // emerge continuously as the camera crosses the head-on pose.
                if (sp < 0 && j >= 2 && j <= 4) {
                    float back = a - 34 * sy;
                    float gain = unit(-2 * sp);
                    left += gain * glow((back + at) / 15);
                    right += gain * glow((back - at) / 17);
                    stripe += gain * (glow((back + at) / 6) + .75f * glow((back - at) / 7));
                }
                float bright = glow((a + 144 - 51 * sy) / 23);
                float white = 0, color = 0;
                if (j <= 1) {
                    white = j == 0 ? 2 : 36 + 36 * bright + 13 * left;
                    color =
                        j == 0 ? 0 : power * (35 * glow((fabsf(a) - 165 - 12 * sy) / 32) + 9 * (left + right));
                } else if (j <= 4) {
                    float w = j == 3 ? 1.f : j == 2 ? .41f : .6f;
                    white = 4 + w * (34 * left + 25 * right + 39 * stripe);
                    color = power * w *
                            (21 * glow((az - 69) / 19) + 16 * glow((az + 64) / 23) * unit((angle + 121) / 150));
                } else if (j == 5)
                    white = 3;
                else if (j == 6)
                    white = 23 + 12 * left + 5 * right;
                else
                    white = 1;
                vertex(d * hub[j].r, hub[j].z, white, color);
            }
        }
        vertex({0, 0}, 12, 0, 0);
        // Advance with a fixed angular step. Only the final section changes
        // length, so specular details never slide as the speed increases.
        int n = std::clamp(int(ceilf((angle - start) * guideSteps / sweep)), 0, guideSteps);
        count = faces - 6 * (guideSteps - n);
        if (!n)
            return;
        Vec d = polar(start), rot = polar(sweep / guideSteps);
        for (int i = 0; i <= n; i++) {
            if (i == n)
                d = polar(angle);
            float view = -(cam.cp * sy * d.x + sp * d.y);
            float a = std::min(angle, start + i * (sweep / guideSteps));
            float grazing = glow((a + 100) / 36) * unit(.62f + 1.75f * sy);
            float exposure = (.98f + .17f * view - .28f * grazing) * power;
            float tick = glow((i % (guideSteps / 12) == 0 ? 0.f : 1.f) / .55f) * power;
            vertex(d * guide[0].r, guide[0].z, 247 * power, 75 * power);
            vertex(d * guide[1].r, guide[1].z, 101 * exposure + 22 * tick, 167 * exposure);
            vertex(d * guide[2].r, guide[2].z, 16 * exposure + 6 * tick, 76 * exposure);
            vertex(d * guide[3].r, guide[3].z, 2, 0);
            d = turn(d, rot);
        }
    }
};

#ifdef HALO_STRIP_LIGHT
// Unsigned distance to the original centreline in 1/32 of a design unit.
// Build once in the heap-owned renderer. Both workers then reuse the same
// small read-only atlas, including while the display rotates through 360°.
struct Digits {
    static constexpr int pitch = 48, height = 56, inset = 6;
    uint8_t data[10][height * pitch];
    Digits() {
        std::memset(data, 255, sizeof(data));
        for (int n = 0; n < 10; ++n) {
            const auto &g = glyphs[n];
            for (int k = 1; k < g.count; ++k) {
                auto p = strokes[g.start + k - 1], q = strokes[g.start + k];
                if (p.x == 255 || q.x == 255)
                    continue;
                Vec a{inset + p.x * .25f, inset + p.y * .25f}, b{inset + q.x * .25f, inset + q.y * .25f};
                Vec d = b - a;
                float inv = 1.f / std::max(.001f, d.x * d.x + d.y * d.y);
                int y0 = std::max(0, int(std::min(a.y, b.y)) - inset);
                int y1 = std::min(height, int(std::max(a.y, b.y)) + inset + 1);
                int x0 = std::max(0, int(std::min(a.x, b.x)) - inset);
                int x1 = std::min(pitch, int(std::max(a.x, b.x)) + inset + 1);
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x) {
                        Vec v{x - a.x, y - a.y};
                        Vec e = v - d * unit((v.x * d.x + v.y * d.y) * inv);
                        auto &dot = data[n][y * pitch + x];
                        dot = std::min<int>(dot, int(sqrtf(e.x * e.x + e.y * e.y) * 32.f + .5f));
                    }
            }
        }
    }
};
#endif

// Anti-aliased vector overlay in the same 466 px RGB565 target. Each stroke is
// bounded locally, so a 1 px pointer never scans the whole screen.
struct Ink {
    uint16_t *dst;
    int stride;
    const Camera &cam;
    int firstRow = 0, lastRow = side;
#ifdef HALO_STRIP_LIGHT
    const Digits &digits;
    void label(const char *str, Affine loc, float h) const {
        // Invert the actual projected basis, including installation roll. Sample
        // the distance field at each display pixel, never scale a bitmap label.
        auto axis = [&](Vec v) { return Vec{v.x * cam.cs - v.y * cam.sn, v.x * cam.sn + v.y * cam.cs}; };
        Vec u = axis(loc.u) * (h * 1.056f / 44), v = axis(loc.v) * (h / 44);
        Vec center = cam.leveled(loc.origin);
        float width = -5.8f;
        for (auto p = str; *p; ++p)
            width += glyph(*p).width + 5.8f;
        float dy = fabsf(u.y) * (width * .5f + 5) + fabsf(v.y) * 27;
        if (center.y + dy < firstRow || center.y - dy >= lastRow)
            return;
        constexpr int one = 4096;
        float inv = one / (u.x * v.y - u.y * v.x);
        Vec dx{v.y * inv, -u.y * inv}, row{-v.x * inv, u.x * inv};
        int du = int(dx.x), dv = int(dx.y);
        int strength = int(256 * (h / 44) * cam.k * (1 - .23f * (1 - cam.cp)));
        Vec origin = center - u * (width * .5f);
        for (auto p = str; *p; ++p) {
            const auto &g = glyph(*p);
            const auto *field = digits.data[*p - '0'];
            Vec mid = origin + u * (.5f * g.width);
            float rx = fabsf(u.x) * (.5f * g.width + 5) + fabsf(v.x) * 27;
            float ry = fabsf(u.y) * (.5f * g.width + 5) + fabsf(v.y) * 27;
            int x0 = std::max(0, int(mid.x - rx)), x1 = std::min(side, int(mid.x + rx + 1));
            // Round in glyph space before clipping so either worker generates
            // exactly the same subpixel samples on the row where they meet.
            int top = int(mid.y - ry);
            int y0 = std::max(firstRow, top), y1 = std::min(lastRow, int(mid.y + ry + 1));
            Vec begin = dx * (x0 + .5f - origin.x) + row * (top + .5f - origin.y);
            int a0 = int(begin.x) + Digits::inset * one + (y0 - top) * int(row.x);
            int b0 = int(begin.y) + (22 + Digits::inset) * one + (y0 - top) * int(row.y);
            for (int y = y0; y < y1; ++y, a0 += int(row.x), b0 += int(row.y)) {
                auto *out = dst + stride * y;
                int a = a0, b = b0;
                for (int x = x0; x < x1; ++x, a += du, b += dv) {
                    if (unsigned(a) >= (Digits::pitch - 1) * one || unsigned(b) >= (Digits::height - 1) * one)
                        continue;
                    auto sample = field + (a >> 12) + (b >> 12) * Digits::pitch;
                    if (sample[0] > 208)
                        continue;
                    int f = (a >> 7) & 31, t = (b >> 7) & 31;
                    int l = sample[0] * (32 - f) + sample[1] * f;
                    int r = sample[Digits::pitch] * (32 - f) + sample[Digits::pitch + 1] * f;
                    int dist = (l * (32 - t) + r * t) >> 10;
                    int alpha = 16 + (((94 - dist) * strength) >> 8);
                    if (alpha >= 32)
                        out[x] = 0xffff;
                    else if (alpha > 0)
                        out[x] = blend(0, 0xffff, alpha);
                    else if (alpha > -32)
                        out[x] = blend(out[x], 0, 32 + alpha);
                }
            }
            origin = origin + u * (g.width + 5.8f);
        }
    }
#endif
    static uint16_t blend(uint16_t a, uint16_t b, unsigned t) {
        constexpr uint32_t mask = 0x07e0f81fu;
        uint32_t x = (uint32_t(a) * 0x10001u) & mask, y = (uint32_t(b) * 0x10001u) & mask;
        uint32_t z = ((x * (32 - t) + y * t) >> 5) & mask;
        return uint16_t(z | (z >> 16));
    }
    void line(Vec a, Vec b, float width, uint16_t color, int opacity = 32) const {
        if (cam.sn != 0 || cam.cs != 1) {
            a = cam.leveled(a);
            b = cam.leveled(b);
        }
        float r = (width + 1) * .5f;
        if (std::max(a.y, b.y) + r < firstRow || std::min(a.y, b.y) - r >= lastRow)
            return;
        stroke(a, b, width, color, opacity);
    }
    void stroke(Vec a, Vec b, float width, uint16_t color, int opacity) const {
        Vec delta = b - a;
        float len2 = delta.x * delta.x + delta.y * delta.y;
        if (len2 > 144) {
            Vec mid = (a + b) * .5f;
            stroke(a, mid, width, color, opacity);
            stroke(mid, b, width, color, opacity);
            return;
        }
        float r = (width + 1) * .5f;
        int x0 = std::max(0, int(std::min(a.x, b.x) - r)), x1 = std::min(side - 1, int(std::max(a.x, b.x) + r));
        int y0 = std::max(firstRow, int(std::min(a.y, b.y) - r)),
            y1 = std::min(lastRow - 1, int(std::max(a.y, b.y) + r));
        // Advance the dot and cross products along each scanline. The
        // perpendicular distance applies between endpoints, and a circular
        // end cap applies beyond each one. Avoid a vector projection per pixel.
        float scale = opacity / std::max(1.f, width);
        float weight = len2 > 1e-6f ? scale / len2 : 0;
        float peak = r * r * scale;
        float dx0 = x0 + .5f - a.x;
        for (int y = y0; y <= y1; y++) {
            float dy = y + .5f - a.y;
            float dot = dx0 * delta.x + dy * delta.y;
            float cross = dx0 * delta.y - dy * delta.x;
            auto *row = dst + y * stride;
            for (int x = x0; x <= x1; x++, dot += delta.x, cross += delta.y) {
                float coverage;
                if (dot > 0 && dot < len2) {
                    coverage = peak - cross * cross * weight;
                } else {
                    Vec end = dot <= 0 ? a : b;
                    float ex = x + .5f - end.x, ey = y + .5f - end.y;
                    coverage = peak - (ex * ex + ey * ey) * scale;
                }
                if (coverage < .5f)
                    continue;
                int alpha = std::min(opacity, int(coverage + .5f));
                row[x] = alpha == 32 ? color : blend(row[x], color, alpha);
            }
        }
    }
    void arc(float r, float a, float b, float z, float width, uint16_t color, int opacity = 32,
             float shift = 0) const {
        if (a == b)
            return;
        int n = 1 + int(fabsf(b - a) / 2.5f);
        Vec d = polar(a), rot = polar((b - a) / n);
        Vec prev = cam.point(d * r, z) + Vec{0, shift};
        for (int i = 0; i < n; i++) {
            d = turn(d, rot);
            Vec next = cam.point(d * r, z) + Vec{0, shift};
            line(prev, next, width, color, opacity);
            prev = next;
        }
    }
    static const Glyph &glyph(char c) {
        if (c >= '0' && c <= '9')
            return glyphs[c - '0'];
        for (auto &g : glyphs)
            if (g.code == c)
                return g;
        return glyphs[17];
    }
    void write(const char *str, Affine loc, float y, float h, float w, float pen, uint16_t color,
               float gap = 5.8f) const {
        float x = gap;
        for (auto p = str; *p; p++)
            x -= glyph(*p).width + gap;
        x *= .5f;
        Vec origin = loc.at(0, y);
        Vec u = loc.u * (w * h / 44), v = loc.v * (h / 44);
        float width = std::max(1.f, h * (pen / 44) * cam.k * (1 - .23f * (1 - cam.cp)));
        for (auto p = str; *p; p++) {
            auto &g = glyph(*p);
            Vec prev{};
            bool join = false;
            for (int i = 0; i < g.count; i++) {
                Knot pt = strokes[g.start + i];
                if (pt.x == 255) {
                    join = false;
                    continue;
                }
                Vec next = origin + u * (x + pt.x * .25f) + v * (pt.y * .25f - 22);
                if (join)
                    line(prev, next, width, color);
                join = true;
                prev = next;
            }
            x += g.width + gap;
        }
    }
    static char *number(char *s, int value) {
        if (value < 0) {
            *s++ = '-';
            *s = 0;
            return s;
        }
        value = std::min(value, 9999);
        for (int p = 1000; p > 0; p /= 10)
            if (value >= p || p == 1)
                *s++ = char('0' + value / p % 10);
        *s = 0;
        return s;
    }
    void needle(float angle) const {
        const Vec d = polar(angle);
        line(cam.point(d * 81.7f, 12), cam.point(d * 213.4f), 1.12f, 0xffff);
    }
    void overlay(const Input &in, Result &result, float angle, const Tint &tint, uint16_t alarm,
                 bool bake = false) const {
        constexpr uint16_t white = 0xffff;
        float s = cam.k;
        if (angle > start) {
            const auto glowColor = rgb(119 + tint.r / 2, 119 + tint.g / 2, 119 + tint.b / 2);
#ifdef HALO_STRIP_LIGHT
            arc(210, start, angle, -37.44f, 5.5f, glowColor, 9);
#else
            arc(210, start, angle, -37.44f, 10, tint.at(255), 4);
            arc(210, start, angle, -37.44f, 4.5f, glowColor, 8);
#endif
            arc(210, start, angle, -37.44f, 2.05f, white);
            arc(213, start, angle, 0, 1.03f, hex(0xe0e5f2));
        }
        if (!in.alert && !bake) {
#ifndef HALO_STRIP_LIGHT
            arc(rim, 78.5f, 120, 0, 7.5f, alarm, 3);
#endif
            arc(rim, 78.5f, 120, 0, 5.1f * s, alarm);
        }
        for (int i = 0; i <= 60; i++) {
            float a = start + i * (sweep / 60);
            Vec d = polar(a);
            bool major = i % 5 == 0;
            line(cam.point(d * (major ? 199 : 205)), cam.point(d * 213), s * (major ? 3.25f : 1.29f),
                 major ? white : hex(0xbbc4da), major ? 32 : 12 + int(13 * unit(1 - fabsf(a - angle) / 16)));
        }
        if (in.speed >= 0 && !bake)
            needle(angle);
        // The centre cap catches the strip light on its far edge. The
        // glint stays on the bevel as the top recedes with the G camera.
        Vec d = polar(0), rot = polar(360.f / rimSteps);
        Vec prev = cam.point(d * 81, 11.5f);
        for (int i = 0; i < rimSteps; ++i) {
            d = turn(d, rot);
            Vec next = cam.point(d * 81, 11.5f);
            float front = unit(d.y + .38f * d.x * cam.sy);
            int l = int(195 - 151 * front + 19 * glow((d.x - cam.sy) / .34f));
            uint16_t c = rgb(l * 89 / 100, l, l * 116 / 100);
#ifndef HALO_STRIP_LIGHT
            line(prev, next, 3.35f, c, 3);
#endif
            line(prev, next, 1.3f + .85f * front, c, 29);
            prev = next;
        }
        marks(in, bake);
        if (!bake)
            readings(in, result);
    }
    void marks(const Input &in, bool bake) const {
        [[maybe_unused]] constexpr uint16_t white = 0xffff;
        char text[10];
        for (int n = 0; n <= 240; n += 20) {
            float a = start + sweep * n / 240;
            float hot = bake ? 0.f : glow((in.speed - n) / 15.5f);
            auto loc = cam.local(polar(a) * (160 - 3 * hot), 0);
            number(text, n);
#ifdef HALO_STRIP_LIGHT
            label(text, loc, 16.2f + 8.5f * hot);
#else
            auto shadow = loc;
            shadow.origin.y += 1;
            write(text, shadow, 0, 16.2f + 8.5f * hot, 1.056f, 7, 0);
            write(text, loc, 0, 16.2f + 8.5f * hot, 1.056f, 5.45f, white);
#endif
        }
    }
    void speedText(const Input &in) const {
        constexpr uint16_t white = 0xffff;
        char text[10];
        auto cap = cam.local({0, 0}, 12);
        number(text, in.speed);
        write(text, cap, -14.1f, 50, 1.015f, 5.95f, in.over ? hex(0xffc36e) : white);
    }
    void readings(const Input &in, Result &result) const {
        speedText(in);
        char text[10];
        auto cap = cam.local({0, 0}, 12);
        text[0] = in.gear ? in.gear : '-';
        text[1] = 0;
        write(text, cap, 38, 27, 1.08f, 6.4f, in.gear == 'R' ? hex(0xffb350) : hex(0xf6f8ff));
        float shift = 0;
        if (!in.footer) {
            if (in.alert) {
                float top = std::min(cam.point(polar(200) * 158, -55).y, cam.point(polar(160) * 158, -55).y);
                shift = std::max(0.f, 358 - top);
            }
            if (in.energyArc && in.soc >= 0) {
                uint16_t energy = in.soc < 15 ? hex(0xffae48) : hex(in.accent);
                float end = 200 - 40 * unit(in.soc * .01f);
                arc(158, 200, 160, -55, 2.15f, hex(0x888d99), 32, shift);
#ifndef HALO_STRIP_LIGHT
                arc(158, 200, end, -55, 6.5f, energy, 6, shift);
#endif
                arc(158, 200, end, -55, 2.4f, energy, 32, shift);
            }
            auto loc = cam.local({0, in.energyArc ? 195.f : 178.f}, -55);
            loc.origin.y += shift;
            int value = in.range ? in.km : in.soc;
            char *tail = number(text, value);
            std::strcpy(tail, in.range ? " km" : "%");
            const auto ink = value < 0 ? hex(0x89929a)
                             : in.soc >= 0 && in.soc < 15 ? hex(0xffbb67) : hex(0xf6f7ff);
            write(text, loc, 0, 20.0f, 1.f, 5.9f, ink, 3.9f);
        }
        auto tap = cam.point({0, 178}, -55);
        result.tapX = int(tap.x + .5f);
        result.tapY = int(tap.y + shift + .5f);
    }
};
} // namespace

struct Renderer::State {
    Mesh mesh;
    a3d::TileBinner bins;
#ifdef HALO_STRIP_LIGHT
    // Two flat light passes from the same scanline mesh. The unlit pass
    // contains the bowl and scale marks. The red pass encodes illumination
    // separately from neutral highlights for fast recoloring at any speed.
    struct Plate {
        uint16_t cold[side * side], guide[side * side];
        uint16_t color[2048];
        int key;
        bool ready;
        struct Chord {
            int16_t l, r, a, b;
        };
        Chord arc[side];
        uint16_t *last;
        float previous;
        int stride;
        Result hit;
    };
    Plate *plate = nullptr;
    Scanline::Bins<faces> buckets;
    Digits digits;
    StripLight::Pair palette[tex * tex];
    // Separate strips tolerate gaps left by the short-lived Wi-Fi stacks.
    // The shared vertex array lives with the larger mesh in external memory.
    StripLight *lights[2]{};
    StripLight::Vertex points[vertices];
    struct Scratch {
        uint16_t indices[3 * faces];
    } scratch[2];
#else
    uint16_t palette[4][tex * tex];
    uint16_t indices[3 * faces];
    a3d::SoftBackend backend;
    a3d::TextureHandle map;
    uint16_t depth[side * strip], shade[tex * tex];
#endif
    bool ready = false;
    int lastHue = -1;
    State() {
#ifdef HALO_STRIP_LIGHT
        for (auto &light : lights) {
#ifdef ESP_PLATFORM
            constexpr auto fast = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
            void *block = nullptr;
            if (heap_caps_get_free_size(fast) >= sizeof(StripLight) + 36 * 1024)
                block = heap_caps_malloc(sizeof(StripLight), fast);
            if (!block)
                block = heap_caps_malloc(sizeof(StripLight), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (block)
                light = new (block) StripLight;
#else
            light = new (std::nothrow) StripLight;
#endif
            if (!light)
                return;
        }
#else
        if (!bins.configure(side, side, side, strip, faces, vertices))
            return;
        bins.setCulling(1);
        // Render interpolated shade indices, then quantize the material
        // with stable 2x2 ordered dithering before the crisp HUD pass.
        for (int i = 0; i < tex * tex; ++i)
            shade[i] = i;
        map = backend.createTexture(tex, tex, 0, shade);
        if (!map.valid())
            return;
        backend.setCulling(1);
        backend.setViewportSize(side, side);
        backend.setZBuffer(depth);
        backend.setShading(a3d::Shading::Unlit, a3d::TextureMode::Perspective);
#endif
        ready = true;
    }
#ifdef HALO_STRIP_LIGHT
    ~State() {
#ifdef ESP_PLATFORM
        if (plate)
            heap_caps_free(plate);
#else
        delete plate;
#endif
        for (auto *light : lights) {
#ifdef ESP_PLATFORM
            if (light) {
                light->~StripLight();
                heap_caps_free(light);
            }
#else
            delete light;
#endif
        }
    }
#else
    ~State() {
        if (map.valid())
            backend.destroyTexture(map);
    }
#endif
    void material(int hue, const Tint &t) {
        if (hue == lastHue)
            return;
        lastHue = hue;
        for (int j = 0; j < tex; j++) {
            int v = light(j);
            int r = v * (32 + t.r * 7 / 8) / 255, g = v * (32 + t.g * 7 / 8) / 255,
                b = v * (32 + t.b * 7 / 8) / 255;
            for (int i = 0; i < tex; i++) {
                int c = light(i);
                auto shade = [&](int bias) {
                    return rgb(std::min(255, (c * 243 >> 8) + r + bias), std::min(255, c + g + (bias >> 1)),
                               std::min(255, (c * 276 >> 8) + b + bias));
                };
#ifdef HALO_STRIP_LIGHT
                palette[j * tex + i] = {shade(1) | (uint32_t(shade(5)) << 16),
                                        shade(7) | (uint32_t(shade(3)) << 16)};
#else
                constexpr int biases[] = {1, 5, 7, 3};
                for (int phase = 0; phase < 4; ++phase)
                    palette[phase][j * tex + i] = shade(biases[phase]);
#endif
            }
        }
    }
#ifdef HALO_STRIP_LIGHT
    bool lightBand(uint16_t *dst, int stride, int first, int end, Scratch &buf, const uint8_t *insets) const {
        StripLight &light = *lights[first != 0];
        for (int t = first; t < end; ++t) {
            int x, y, w, h;
            bins.tileRect(t, x, y, w, h);
            int count = bins.buildTileIndices(t, mesh.ix, buf.indices, faces);
            if (count < 0)
                return false;
            light.draw(points, buf.indices, count, y, h);
            light.resolve(dst, stride, y, h, palette, insets);
        }
        return true;
    }
#endif
#ifdef HALO_STRIP_LIGHT
    bool preparePlate(Dispatch split) {
        if (plate)
            return true;
#ifdef ESP_PLATFORM
        plate = static_cast<Plate *>(
            heap_caps_aligned_calloc(64, 1, sizeof(Plate), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
        plate = new (std::nothrow) Plate{};
#endif
        if (!plate)
            return false;
        Input bake{};
        bake.fixedTint = true;
        bake.accent = 0xff0000;
        bake.scanline = true;
        bake.speed = 0;
        paint(plate->cold, side, bake, split, true);
        bake.speed = 240;
        paint(plate->guide, side, bake, split, true);
        // R5 and G6 represent light plus neutral material and neutral alone.
        for (auto &p : plate->guide)
            p >>= 5;
        for (int y = 0; y < side; ++y) {
            const float v = y + .5f - half;
            int outer = int(sqrtf(std::max(0.f, 227 * 227 - v * v)) + .5f);
            int inner = int(sqrtf(std::max(0.f, 127 * 127 - v * v)));
            plate->arc[y] = {int16_t(side / 2 - outer), int16_t(side / 2 + outer), int16_t(side / 2 - inner),
                             int16_t(side / 2 + inner)};
        }
        return true;
    }
    Result retained(uint16_t *dst, int stride, const Input &in, const Camera &cam, int key, Tint tint,
                    float angle, uint16_t alarm, Dispatch split) {
        auto &b = *plate;
        if (!b.ready || b.key != key) {
            for (int i = 0; i < 2048; ++i) {
                int base = (i & 63) * 4;
                int energy = std::max(0, (i >> 6) * 8 - base);
                b.color[i] = rgb(base + (tint.r * energy >> 8), base + (tint.g * energy >> 8),
                                 base + (tint.b * energy >> 8));
            }
            b.key = key;
            b.ready = true;
        }
        Result result{0, 0, mesh.count, (side + strip - 1) / strip, 0, 0};
        // A short sweep lies inside the box of its four endpoints plus
        // at most 1.3 px of curvature. Restore it before lighting this frame.
        const bool patch = in.speedOnly && dst == b.last && stride == b.stride &&
                           fabsf(angle - b.previous) <= 12 && !in.alert && !in.energyArc;
        const Vec old = polar(b.previous), now = polar(angle);
        auto bounds = [](float a, float b) {
            const float l = std::min(a, b), r = std::max(a, b);
            return std::pair<int, int>{std::max(0, int(half + std::min(80 * l, 227 * l)) - 5),
                                       std::min(side, int(half + std::max(80 * r, 227 * r)) + 6)};
        };
        const auto horizontal = bounds(old.x, now.x), vertical = bounds(old.y, now.y);
        if (patch)
            result = b.hit;
        // Intersect the illuminated polar wedge with each row. At most two
        // spans lie below the centre. Pixel centres never fall on the horizon.
        const float slope = tanf(angle * rad), stop = tanf(start * rad);
        auto draw = [&](unsigned band) {
            // Bias the split to share the cost of speed strokes on a
            // patch. Full frames also draw the lower gear and battery.
            const int middle = split ? (patch ? 226 : 197) : side;
            const int first = band ? middle : 0, end = band ? side : middle;
            for (int y = first; y < end; ++y) {
                auto *out = dst + y * stride;
                const auto *src = b.guide + y * side;
                auto clear = [&](int l, int r) {
                    std::memcpy(out + l, b.cold + y * side + l, (r - l) * sizeof(uint16_t));
                };
                if (patch) {
                    if (y >= vertical.first && y < vertical.second)
                        clear(horizontal.first, horizontal.second);
                    if (y >= 182 && y < 255)
                        clear(130, 336); // speed, up to four digits
                    if (y >= 180 && y < 356)
                        clear(422, 466); // redline
                    if (y >= 90 && y < 136)
                        clear(170, 296); // demo marker
                } else {
                    clear(0, side);
                }
                if (angle <= start)
                    continue;
                const float v = half - y - .5f;
                auto cross = [&](float t) { return int(std::clamp(half + v * t, 0.f, float(side))); };
                const auto &q = b.arc[y];
                auto light = [&](int left, int right) {
                    auto paint = [&](int first, int end) {
                        for (int x = first; x < end; ++x)
                            out[x] = b.color[src[x]];
                    };
                    paint(std::max<int>(left, q.l), std::min<int>(right, q.a));
                    paint(std::max<int>(left, q.b), std::min<int>(right, q.r));
                };
                if (v > 0) {
                    if (angle > -90)
                        light(0, angle >= 90 ? side : cross(slope));
                } else {
                    light(angle < -90 ? cross(slope) : 0, cross(stop));
                    if (angle > 90)
                        light(cross(slope), side);
                }
            }
            Ink ink{dst, stride, cam, first, end, digits};
            if (!in.alert)
                ink.arc(rim, 78.5f, 120, 0, 5.1f * cam.k, alarm);
            if (in.speed >= 0)
                ink.needle(angle);
            if (patch) {
                ink.speedText(in);
                return;
            }
            Result hit{};
            ink.readings(in, hit);
            if (!band) {
                result.tapX = hit.tapX;
                result.tapY = hit.tapY;
            }
        };
        if (split)
            split([](void *p, unsigned b) { (*static_cast<decltype(draw) *>(p))(b); }, &draw);
        else
            draw(0);
        b.hit = result;
        b.last = dst;
        b.stride = stride;
        b.previous = angle;
        return result;
    }
#endif
    Result paint(uint16_t *dst, int stride, const Input &in, [[maybe_unused]] Dispatch split,
                 [[maybe_unused]] bool bake = false) {
        Camera cam(in);
        const auto hue = hues[std::clamp(in.speed, 0, 240)];
        int h = in.over ? 28 : int(hue.guide) + in.hueOffset;
        Tint tint(h);
        if (in.fixedTint && !in.over) {
            // Keep the same material cache while separating RGB keys from hue angles.
            h = 0x1000000 | int(in.accent & 0xffffff);
            tint.r = (in.accent >> 16) & 255;
            tint.g = (in.accent >> 8) & 255;
            tint.b = in.accent & 255;
        }
        float angle = start + sweep * unit(in.speed / 240.f);
#ifdef HALO_STRIP_LIGHT
        if (in.scanline) {
            if (in.prewarm && !in.retained && !bake)
                preparePlate(split);
            if (in.retained && !in.level && !in.tiltX && !in.tiltY && preparePlate(split)) {
                const auto alarm = Tint(hue.redline + in.hueOffset).at(235);
                return retained(dst, stride, in, cam, h, tint, angle, alarm, split);
            }
            if (plate)
                plate->last = nullptr;
            // Palette depends only on hue. The other core computes geometry
            // concurrently, and both complete before either reads the palette.
            auto prepare = [&](unsigned index) {
                if (index) {
                    material(h, tint);
                    return;
                }
                mesh.shape(cam, angle, unit(in.speed / 11.f));
                Scanline::project(points, mesh.xyz, mesh.uv, mesh.used, cam.m);
                buckets.build(points, mesh.ix, mesh.count);
            };
            if (split && h != lastHue)
                split([](void *p, unsigned j) { (*static_cast<decltype(prepare) *>(p))(j); }, &prepare);
            else {
                material(h, tint);
                prepare(0);
            }
            Result result{0, 0, mesh.count, (side + strip - 1) / strip, cam.yaw, cam.pitch};
            const auto alarm = Tint(hue.redline + in.hueOffset).at(235);
            auto band = [&](unsigned index) {
                // Core 1 also feeds the panel. Give it the smaller lower band.
                static_assert(strip == 20 && side == 466);
                const int middle = split ? 13 * strip : side;
                int first = index ? middle : 0, end = index ? side : middle;
                Scanline::draw(dst, stride, first, end, in.insets, points, mesh.ix, buckets,
                               lights[index]->workspace(), palette);
                Result hit{};
                Ink{dst, stride, cam, first, end, digits}.overlay(in, hit, angle, tint, alarm, bake);
                if (!index) {
                    result.tapX = hit.tapX;
                    result.tapY = hit.tapY;
                }
            };
            if (split)
                split([](void *p, unsigned j) { (*static_cast<decltype(band) *>(p))(j); }, &band);
            else
                band(0);
            return result;
        }
        // No A3D bin storage is needed on the scanline path.
        if (!bins.tileCount()) {
            if (!bins.configure(side, side, side, strip, faces, vertices))
                return {};
            bins.setCulling(1);
        }
#endif
        material(h, tint);
        mesh.shape(cam, angle, unit(in.speed / 11.f));
        if (!bins.bin(mesh.xyz, mesh.used, mesh.ix, mesh.count, cam.m))
            return {};
        Result result{0, 0, mesh.count, bins.tileCount(), cam.yaw, cam.pitch};
        const auto alarm = Tint(hue.redline + in.hueOffset).at(235);
#ifdef HALO_STRIP_LIGHT
        StripLight::prepare(bins, mesh.uv, points, mesh.used);
        bool ok[2]{};
        auto draw = [&](unsigned band) {
            int boundary = split ? (bins.tileCount() + 1) / 2 : bins.tileCount();
            int first = band ? boundary : 0, end = band ? bins.tileCount() : boundary;
            if (!lightBand(dst, stride, first, end, scratch[band], in.insets))
                return;
            int beginRow = first * strip;
            int endRow = std::min(side, end * strip);
            Result hit{};
            Ink{dst, stride, cam, beginRow, endRow, digits}.overlay(in, hit, angle, tint, alarm);
            if (!band) {
                result.tapX = hit.tapX;
                result.tapY = hit.tapY;
            }
            ok[band] = true;
        };
        if (split)
            split([](void *fn, unsigned i) { (*static_cast<decltype(draw) *>(fn))(i); }, &draw);
        else
            draw(0);
        if (!ok[0] || (split && !ok[1]))
            return {};
#else
        a3d::ProjectedBatch batch{};
        batch.indices = indices;
        batch.screenX = bins.screenX();
        batch.screenY = bins.screenY();
        batch.screenW = bins.screenW();
        batch.behind = bins.behind();
        batch.texcoords = mesh.uv;
        batch.indTexcoords = indices;
        batch.texture = map;
        for (int t = 0; t < bins.tileCount(); t++) {
            int x, y, w, height;
            bins.tileRect(t, x, y, w, height);
            const int n = bins.buildTileIndices(t, mesh.ix, indices, faces);
            if (n < 0)
                return {};
            auto *out = dst + y * stride;
            for (int i = 0; i < height; i++)
                std::fill_n(out + i * stride, w, uint16_t(0));
            batch.nbTriangles = n;
            if (!batch.nbTriangles)
                continue;
            backend.setTarget(out, w, height, stride);
            backend.setOffset(x, y);
            backend.clearZBuffer();
            backend.drawTrianglesProjected(batch);
            for (int i = 0; i < height; ++i) {
                auto *row = out + i * stride;
                const int parity = 2 * ((i + y) & 1);
                const auto *even = palette[parity];
                const auto *odd = palette[parity + 1];
                for (int u = 0; u < w; u += 2) {
                    row[u] = even[row[u] & (tex * tex - 1)];
                    row[u + 1] = odd[row[u + 1] & (tex * tex - 1)];
                }
            }
        }
        Ink{dst, stride, cam}.overlay(in, result, angle, tint, alarm);
#endif
        return result;
    }
};
Renderer::~Renderer() { reset(); }
void Renderer::reset() {
    delete state_;
    state_ = nullptr;
}
Result Renderer::render(uint16_t *dst, int stride, const Input &in, Dispatch split) {
    if (!dst || stride < side)
        return {};
    if (!state_) {
        auto *ptr = new (std::nothrow) State;
        if (!ptr || !ptr->ready) {
            delete ptr;
            return {};
        }
        state_ = ptr;
    }
    return state_->paint(dst, stride, in, split);
}
bool Renderer::exportPlates(uint16_t *cold, uint16_t *guide, int16_t *arc) const {
#ifdef HALO_STRIP_LIGHT
    if (!state_ || !state_->plate || !cold || !guide || !arc)
        return false;
    const auto &p = *state_->plate;
    std::memcpy(cold, p.cold, sizeof(p.cold));
    std::memcpy(guide, p.guide, sizeof(p.guide));
    for (int y = 0; y < side; ++y) {
        arc[y * 4 + 0] = p.arc[y].l;
        arc[y * 4 + 1] = p.arc[y].r;
        arc[y * 4 + 2] = p.arc[y].a;
        arc[y * 4 + 3] = p.arc[y].b;
    }
    return true;
#else
    (void)cold; (void)guide; (void)arc;
    return false;
#endif
}
} // namespace dial::halo
