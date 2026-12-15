// The S3 draws only the soft reflections at half density. Keep A3D's camera,
// clipping, binned triangle order and depth. Never scale the vector HUD.
#pragma once
#include "halo.hpp"
#include <a3d/a3d_binner.h>
#include <algorithm>
#include <cmath>
#include <cstring>
namespace dial::halo {
class StripLight {
    struct Gradient {
        float x, y;
    };
    static constexpr int width = side / 2, rows = strip / 2;
    static_assert(side % 2 == 0 && strip % 2 == 0);
    // A texel stores 16-bit reciprocal depth then two independent 6-bit ramps.
    using Row = uint32_t[width];
    Row grid[rows];

  public:
    struct Vertex {
        float x, y, z, u, v;
    };

  private:
    static int up(float x) {
        int i = int(x);
        return i + (x > i);
    }
    // Use the same edge equation on both sides of a shared edge. The half-open
    // span avoids doubling a sample at the boundary of adjacent triangles.
    void triangle(const Vertex &p, const Vertex &q, const Vertex &r, int top, int bottom) {
        const Vertex *a = &p, *b = &q, *c = &r;
        if (a->y > b->y)
            std::swap(a, b);
        if (b->y > c->y)
            std::swap(b, c);
        if (a->y > b->y)
            std::swap(a, b);
        int y0 = std::max(top, up(a->y)), y1 = std::min(bottom, up(c->y));
        if (y0 >= y1)
            return;
        const float dx1 = b->x - a->x, dx2 = c->x - a->x, dy1 = b->y - a->y, dy2 = c->y - a->y;
        float area = dx1 * dy2 - dx2 * dy1;
        if (fabsf(area) < 1e-5f)
            return;
        const float inv = 1.f / area;
        auto gradient = [=](float x, float y) {
            return Gradient{(x * dy2 - y * dy1) * inv, (y * dx1 - x * dx2) * inv};
        };
        Gradient z = gradient(b->z - a->z, c->z - a->z), u = gradient(b->u - a->u, c->u - a->u),
                 v = gradient(b->v - a->v, c->v - a->v);
        const float slope = dx2 / dy2;
        auto part = [&](const Vertex *p0, const Vertex *p1, int start, int end) {
            if (start >= end)
                return;
            const float other = (p1->x - p0->x) / (p1->y - p0->y);
            for (int y = start; y < end; y++) {
                float dy = y - a->y;
                float l = a->x + slope * dy, h = p0->x + other * (y - p0->y);
                if (l > h)
                    std::swap(l, h);
                const int first = std::max(0, up(l)), last = std::min(width, up(h));
                if (first >= last)
                    continue;
                float dx = first - a->x;
                float col = a->z + dx * z.x + dy * z.y;
                float white = a->u + dx * u.x + dy * u.y;
                float color = a->v + dx * v.x + dy * v.y;
                auto *out = grid[y - top];
                for (int x = first; x < last; ++x) {
                    uint32_t depth = uint32_t(int(col)) << 16;
                    if (depth > out[x])
                        out[x] = depth | ((unsigned(int(color)) & 63u) << 6) | (unsigned(int(white)) & 63u);
                    col += z.x;
                    white += u.x;
                    color += v.x;
                }
            }
        };
        int mid = std::clamp(up(b->y), y0, y1);
        part(a, b, y0, mid);
        part(b, c, mid, y1);
    }
    static unsigned index(uint32_t p) { return p & 4095; }

  public:
    Row *workspace() { return grid; }
    struct Pair {
        uint32_t top, bottom;
    };
    static void prepare(const a3d::TileBinner &bin, const float *uv, Vertex *points, int count) {
        const float *xs = bin.screenX(), *ys = bin.screenY(), *ws = bin.screenW();
        for (int i = 0; i < count; ++i)
            points[i] = {(xs[i] - 1.f) * .5f, (ys[i] - 1.f) * .5f, ws[i] * 65535.f, uv[2 * i] * 64,
                         uv[2 * i + 1] * 64};
    }
    void draw(const Vertex *points, const uint16_t *ix, int count, int y, int height) {
        const int top = y / 2, bottom = (y + height) / 2;
        std::memset(grid, 0, sizeof(Row) * (bottom - top));
        for (int n = 0; n < count; ++n, ix += 3)
            triangle(points[ix[0]], points[ix[1]], points[ix[2]], top, bottom);
    }
    // The palette contains the four ordered dither phases for one light sample.
    // On the S3 the frame starts on a cache line and the stride is even.
    // Preserve support for arbitrary strides in portable previews and tests.
    void resolve(uint16_t *dst, int stride, int y, int h, const Pair *pal, const uint8_t *insets) const {
        for (int i = 0; i < h / 2; ++i) {
            const int py = y + 2 * i;
            auto *row = dst + py * stride;
            int skip = insets ? std::min(insets[py], insets[py + 1]) / 2 : 0;
            if ((reinterpret_cast<uintptr_t>(row) & 3u) == 0 && !(stride & 1)) {
                typedef uint32_t Word __attribute__((may_alias));
                auto *hi = reinterpret_cast<Word *>(row);
                auto *lo = reinterpret_cast<Word *>(row + stride);
                for (int x = skip; x < width - skip; ++x) {
                    const auto &c = pal[index(grid[i][x])];
                    hi[x] = c.top;
                    lo[x] = c.bottom;
                }
            } else {
                for (int x = skip; x < width - skip; ++x) {
                    const auto &c = pal[index(grid[i][x])];
                    std::memcpy(row + 2 * x, &c.top, 4);
                    std::memcpy(row + stride + 2 * x, &c.bottom, 4);
                }
            }
        }
    }
};
} // namespace dial::halo
