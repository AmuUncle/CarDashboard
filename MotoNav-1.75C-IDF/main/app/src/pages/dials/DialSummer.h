#pragma once
// PLAN-082 / T-130：TeslaDial 夏日圆盘（Summer R5）精简版。
// 保留：材质光环 + 81 刻度 + 指针 + Q4 立体浮动数字 + 随速变色 + 双核整帧重画。
// 砍掉：挡位/电量/续航/点击热区/FacePack/增量脏区（Trail/relight/patch）。
// 重力浮动 V1：millis() 正弦相位驱动 bob/sway（周期 3s），无真实 IMU 依赖。
// 单编译单元：本头由 HomePage.h 在全局量之后 include，仅编译一次。
#include <cmath>
#include <cstring>
#include <algorithm>
#include "../../../resources/summer_tables.h"

// RowWorker.h 在 MotoNav.ino 中位于 HomePage.h 之后，这里前向声明即可（外部链接同名函数）。
void parallelRows(void (*fn)(int, int, int), int y0, int y1);

namespace DialSummer {
namespace {
constexpr int side = 466, half = 233;
constexpr float radHalf = 1.81514242f;         // 刻度/指针的半扫角（弧度）
constexpr uint32_t HEIGHT = 209, TRIPLE = 159, STAGGER = 32, DEPTH = 100, AMPLITUDE = 50;
constexpr int TICKS = 81, MAX_SPEED = 200, GLOW = 100;

struct Stop { uint16_t speed; uint32_t color; };
constexpr Stop hues[10] = {
    {0, 0xAA55FF}, {20, 0x386AFF}, {40, 0x05D6FF}, {60, 0x1BEF91}, {75, 0xA0F522},
    {85, 0xFFDB17}, {100, 0xFF8012}, {120, 0xFF293D}, {160, 0xFF3395}, {200, 0xBA49FF},
};

inline uint16_t hx(uint32_t c) {
    return (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f));
}
inline uint16_t rgb8(int r, int g, int b) {
    return (uint16_t)((((r * 31 + 127) / 255) << 11) | (((g * 63 + 127) / 255) << 5) | ((b * 31 + 127) / 255));
}
inline uint16_t blend(uint16_t a, uint16_t b, unsigned amount) {
    constexpr uint32_t mask = 0x07e0f81fu;
    uint32_t x = (uint32_t(a) * 0x10001u) & mask, y = (uint32_t(b) * 0x10001u) & mask;
    uint32_t z = ((x * (32 - amount) + y * amount) >> 5) & mask;
    return (uint16_t)(z | (z >> 16));
}
inline uint16_t ramp(uint16_t a, uint16_t b, int t, int n) {
    return blend(a, b, (unsigned)std::clamp((32 * t + n / 2) / n, 0, 32));
}

// ---- 双核行回调共享状态（主任务在 parallelRows 之前设置，helper 只读） ----
uint16_t *fbG = nullptr;
int strideG = side;
uint16_t colorTable[256];
uint16_t accentG = 0;
int speedG = 0;
float phaseG = 0.f;
int dxG = -1, dyG = 3;

// 随速色标插值（Summer R5 固定 10 段）
uint16_t tint(int speed) {
    uint16_t v = (uint16_t)std::clamp(speed, 0, MAX_SPEED);
    for (unsigned i = 1; i < 10; ++i) {
        if (v < hues[i].speed) {
            auto a = hues[i - 1], b = hues[i];
            return blend(hx(a.color), hx(b.color), 32u * (v - a.speed) / (b.speed - a.speed));
        }
    }
    return hx(hues[9].color);
}

// 256 色表：0..63 黑底（blackBase=1），64..255 按 emission 渐亮到 accent/白唇
void palette(uint16_t accent) {
    for (int i = 0; i < 64; ++i) colorTable[i] = 0;
    const bool cool = (accent & 31) > (accent >> 11);
    const uint16_t edge = blend(accent, cool ? hx(0x396fff) : hx(0xff3c16), 6);
    const uint16_t snow = hx(0xf5f8fa);
    for (int i = 0; i <= 191; ++i) {
        const int emission = std::max(0, (i - 32) * 191 / 159);   // blackBase
        const int k = (emission * GLOW + 50) / 100;
        uint16_t c;
        if (k < 22) c = 0;
        else if (k < 114) c = ramp(0, accent, (k - 22) * (k - 22), 92 * 92);
        else if (k < 151) c = ramp(accent, edge, k - 114, 37);
        else if (k < 173) c = ramp(edge, blend(accent, snow, 8), k - 151, 22);
        else c = ramp(blend(accent, snow, 8), snow, k - 173, 18);
        colorTable[64 + i] = c;
    }
}

// 材质底图逐行查表：blackBase 时上半屏纯黑，下半屏查 material 索引上色
void baseRows(int y0, int y1, int step) {
    for (int y = y0; y < y1; y += step) {
        uint16_t *row = fbG + y * strideG;
        if (y < half) { std::memset(row, 0, side * sizeof(uint16_t)); continue; }
        const uint8_t *map = SummerTables::material + y * side;
        for (int x = 0; x < side; x += 2) {
            uint32_t pair = colorTable[map[x]] | (uint32_t(colorTable[map[x + 1]]) << 16);
            std::memcpy(row + x, &pair, 4);
        }
    }
}

// 抗锯齿辐射线（刻度/指针共用），begin/end 限制 y 范围
void spoke(float angle, int low, int high, uint16_t color, bool needle, int begin = 0, int end = side) {
    const float u = sinf(angle), v = -cosf(angle);
    const bool vertical = std::abs(v) >= std::abs(u);
    const float major = vertical ? v : u, slope = (vertical ? u : v) / major;
    const int sign = major < 0 ? -1 : 1;
    const int first = (int)(low * std::abs(major) + .5f), last = (int)(high * std::abs(major) + .5f);
    for (int i = first; i <= last; ++i) {
        const int a = half + sign * i;
        const int q = (int)((half + sign * i * slope) * 32);
        const int b = q >> 5;
        const int alpha = needle ? 12 + (i - first) * 20 / (last - first + 1) : 30;
        for (int k = -1; k <= 2; ++k) {
            const int w = std::clamp(45 - std::abs((b + k) * 32 - q), 0, 32);
            if (!w) continue;
            const int x = vertical ? b + k : a, y = vertical ? a : b + k;
            if (y < begin || y >= end || x < 0 || x >= side) continue;
            uint16_t &p = fbG[y * strideG + x];
            p = blend(p, color, (unsigned)(w * alpha / 32));
        }
    }
}

void ticks() {
    const uint16_t base = hx(0x686668);
    for (int i = 0; i < TICKS; ++i) {
        const float a = TICKS == 1 ? 0.f : -radHalf + 2 * radHalf * i / (TICKS - 1);
        spoke(a, 183, 201, blend(0, base, (unsigned)(7 + 25 * std::max(0.f, cosf(a)))), false);
    }
}

void hand(int speed) {
    const float theta = -radHalf + 2 * radHalf * (float)std::clamp(speed, 0, MAX_SPEED) / MAX_SPEED;
    const float n = std::clamp((std::abs(theta) - .35f) / .31f, 0.f, 1.f);
    spoke(theta, 181 - (int)(86 * n * n * (3 - 2 * n)), 218, blend(accentG, hx(0xf5f8fa), 28), true);
}

// ---- Q4 立体数字 ----
struct Digit { int x, y, code; };            // Q4 坐标（1/16 px）+ 字形编号
struct Reading { int count, height, width; Digit digits[3]; };

Reading layout(int speed, float phase) {
    const int n = speed >= 100 ? 3 : speed >= 10 ? 2 : 1;
    const int h = n == 3 ? (int)TRIPLE : (int)HEIGHT;
    Reading result{n, h, 0, {}};
    int width = 0;
    int work = speed;
    for (int j = n - 1; j >= 0; --j) {
        const int code = work % 10;
        work /= 10;
        const int w = code == 1 ? 119 : 250;
        const float z = j - (n - 1) * .5f;
        const float bob = sinf(phase - .42f * z) * AMPLITUDE * .076f;   // V1 虚拟重力：正弦上下浮动
        const float step = n == 3 ? STAGGER * .39f : (float)STAGGER;
        width += w;
        result.digits[j] = {-width, (int)std::lround(16 * (260 - h * .5f - z * step + bob)), code};
        if (j) {
            const int left = work % 10;
            width += (code == 1 || left == 1) ? 14
                   : (code == 2 || code == 3 || code == 4 || code == 5 || code == 9 || left == 4) ? -21
                   : -39;
        }
    }
    result.width = std::min(250 * h / 320, 313 * 250 / width);
    const float sway = sinf(phase + .24f) * AMPLITUDE * .035f;          // V1：轻微左右摇摆
    for (int j = 0; j < n; ++j) {
        Digit &d = result.digits[j];
        d.x = (int)std::lround(16 * (233 + sway + (d.x + width * .5f) * result.width / 250));
        d.y = std::clamp(d.y, 16 * 122, 16 * (400 - h));                // digitsOnly 的 y 限幅
    }
    return result;
}

// Q4 水平覆盖：a/b 为 1/16 像素坐标，alpha 混合到像素行
void span(uint16_t *row, int a, int b, uint16_t ink, unsigned alpha = 32) {
    a = std::max(0, a);
    b = std::min(16 * side, b);
    if (a >= b || !alpha) return;
    int i = a >> 4, j = b >> 4;
    if (i == j) { row[i] = blend(row[i], ink, alpha * (b - a) / 16); return; }
    if (a & 15) { row[i] = blend(row[i], ink, alpha * (16 - (a & 15)) / 16); ++i; }
    if (alpha == 32) std::fill(row + i, row + j, ink);
    else for (; i < j; ++i) row[i] = blend(row[i], ink, alpha);
    if (b & 15) row[j] = blend(row[j], ink, alpha * (b & 15) / 16);
}
inline void solid(uint16_t *row, int a, int b, uint16_t c) { span(row, a, b, c); }

uint16_t faceInk(int t, int y, uint16_t accent) {
    const uint16_t base = hx(0xFFFFFF), pearl = blend(base, hx(0xeedff1), 4);
    const uint16_t mid = blend(0, base, 28), end = blend(hx(0xfaf8fa), accent, 6);
    uint16_t ink = t < 9    ? ramp(blend(base, 0, 8), mid, t, 9)
                 : t < 24   ? ramp(mid, pearl, t - 9, 15)
                 : t < 52   ? pearl
                            : ramp(pearl, end, t - 52, 48);
    if (y > 291) {
        const int weight = y < 336 ? (y - 291) * 4 / 45 : y < 378 ? 4 + (y - 336) * 12 / 42
                                                                  : 16 + (y - 378) * 8 / 32;
        ink = blend(ink, blend(0, accent, 23), (unsigned)std::min(weight, 25));
    }
    return ink;
}

struct Runs {
    struct Run { int a, b; uint16_t color; };
    Run r[24];
    int n = 0;
    void append(int a, int b, uint16_t color) {
        while (n && r[n - 1].a >= a) --n;
        if (n && r[n - 1].b > a) r[n - 1].b = a;
        r[n++] = {a, b, color};
    }
    void line(int y, const Reading &v, uint16_t accent, int dx, int dy, bool back) {
        n = 0;
        for (int j = 0; j < v.count; ++j) {
            const Digit d = v.digits[j];
            const int local = (y - dy) * 16 + 8 - d.y;
            if ((unsigned)local >= (unsigned)(v.height * 16)) continue;
            const int t = local * 100 / (v.height * 16);
            const uint16_t ink = back ? blend(hx(0x44434e), accent, t < 66 ? 1u : 7u) : faceInk(t, y, accent);
            const int x = d.x + dx * 16;
            const auto &edges = SummerTables::outline[d.code * 320 + local * 20 / v.height];
            // depth=100 接触阴影：右高数字在左邻数字上投影（仅前景层）
            if (!back && j && n) {
                const int edge = x + edges[0] * v.width / 250;
                if (edges[1] && r[n - 1].b >= edge - 8 && r[n - 1].a < edge - 40) {
                    const int l = std::max(r[n - 1].a + 1, edge - 144);
                    const uint16_t c = r[n - 1].color;
                    for (int k = 0; k < 3; ++k) {
                        const int u = l + (edge - l) * k / 3, u2 = l + (edge - l) * (k + 1) / 3;
                        append(u, u2, blend(c, hx(0x252331), (unsigned)std::min(24u, (unsigned)DEPTH * (3 + 5 * k) / 100)));
                    }
                }
            }
            for (int k = 0; k < 6 && edges[k + 1]; k += 2)
                append(x + edges[k] * v.width / 250, x + edges[k + 1] * v.width / 250, ink);
        }
    }
};

// 每核画自己的 12 行带：先深底影（back），再立体数字（front）
void readingRows(int y0, int y1, int step) {
    (void)step;
    const Reading v = layout(speedG, phaseG);
    for (int top = 84; top < 420; top += 12) {
        if (top < y0 || top + 12 > y1) continue;
        for (int y = top; y < top + 12; ++y) {
            uint16_t *row = fbG + y * strideG;
            Runs back, front;
            back.line(y, v, accentG, dxG, dyG, true);
            front.line(y, v, accentG, dxG, dyG, false);
            for (int i = 0; i < back.n; ++i)  solid(row, back.r[i].a, back.r[i].b, back.r[i].color);
            for (int i = 0; i < front.n; ++i) solid(row, front.r[i].a, front.r[i].b, front.r[i].color);
        }
    }
}
} // namespace

// 全量绘制：底图 → 刻度/指针 → 立体数字。整帧覆盖，无局部擦除。
// V1 虚拟重力：phase 由 millis() 驱动，3s 周期，双核同相位。
void draw(int speed) {
    uint16_t *fb = gfx->getFramebuffer();
    if (!fb) return;
    speed = std::clamp(speed, 0, MAX_SPEED);
    fbG = fb;
    strideG = side;
    speedG = speed;
    phaseG = (float)(millis() % 3000) * .002094395102f;   // 2π/3000
    dxG = -(int)DEPTH / 85;                                // -1
    dyG = std::clamp(1 + (int)DEPTH / 42, 1, 9);           // 3
    accentG = tint(speed);
    palette(accentG);

    parallelRows(baseRows, 0, side);
    ticks();
    hand(speed);
    parallelRows(readingRows, 84, 420);
}

// 缩略图：暗底 + 下半圈彩色光带 + 立体白数字示意（不跑完整渲染）
void mini(int cx, int cy, float r) {
    gfx->drawCircle(cx, cy, r, 0x1083);
    DialCommon::miniArc(cx, cy, r - 2, 180, 360, 0x386A);   // #386AFF 的 RGB565
    DialCommon::miniArc(cx, cy, r - 2, 200, 320, 0xA0F5);   // #A0F522 的 RGB565
    printCentered("88", cx, cy - 2, 2, C_WHITE);
}
void enter() { /* 无动态缓冲，无需初始化 */ }
} // namespace DialSummer
