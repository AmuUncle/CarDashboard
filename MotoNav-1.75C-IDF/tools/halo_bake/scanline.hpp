// Standalone scanline 3D rasterizer for the S3. No dependencies on A3D.
// The dial geometry lies wholly in front of the near plane. The two cores
// own disjoint rows; a triangle crossing the middle is clipped by both.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace dial::halo {
class Scanline {
    static constexpr int width = 233;
    static constexpr int rows = 10;
    using Row = uint32_t[width];
    struct Surface {
        Row *grid;
        int first, end;
    };
    static int ceilPixel(float f) {
        int i = int(f);
        return i + (f > i);
    }
    template <class Vertex>
    static void triangle(const Surface &out, const Vertex &p, const Vertex &q, const Vertex &r) {
        const Vertex *a = &p, *b = &q, *c = &r;
        // Preserve orientation across the sort to reject back faces.
        bool reverse = false;
        if (a->y > b->y) {
            std::swap(a, b);
            reverse = true;
        }
        if (b->y > c->y) {
            std::swap(b, c);
            reverse = !reverse;
        }
        if (a->y > b->y) {
            std::swap(a, b);
            reverse = !reverse;
        }
        int y0 = std::max(ceilPixel(a->y), out.first);
        int y2 = std::min(ceilPixel(c->y), out.end);
        if (y2 <= y0)
            return;
        float dx = c->x - a->x, dy = c->y - a->y;
        float bx = b->x - a->x, by = b->y - a->y;
        float det = bx * dy - dx * by;
        if (std::abs(det) <= .00001f)
            return;

        // Interpolate along the long edge once per scanline. Horizontal
        // increments are fixed point, with enough fractional bits for the
        // longest spindle spans. Limit unused gradients on subpixel slivers.
        const float idy = 1.f / dy, inv = 1.f / det;
        auto across = [&](float f0, float f1, float f2) { return ((f1 - f0) * dy - (f2 - f0) * by) * inv; };
        const float dz = across(a->z, b->z, c->z), du = across(a->u, b->u, c->u), dv = across(a->v, b->v, c->v);
        auto step = [](float f) { return uint32_t(int(std::clamp(f, -1.0e9f, 1.0e9f))); };
        const uint32_t iz = step(dz), iu = step(du), iv = step(dv);
        const float slope = dx * idy;
        auto half = [&](const Vertex *l, const Vertex *h, int start, int end) {
            if (start >= end)
                return;
            float edge = (h->x - l->x) / (h->y - l->y);
            for (int y = start; y < end; ++y) {
                float t = y - a->y;
                float x = a->x + t * slope, x1 = l->x + (y - l->y) * edge;
                int left = std::max(0, ceilPixel(reverse ? x1 : x));
                int right = std::min(width, ceilPixel(reverse ? x : x1));
                if (left >= right)
                    continue;
                float k = t * idy, offset = left - x;
                auto begin = [&](float f0, float f2, float delta) {
                    return step(f0 + k * (f2 - f0) + offset * delta);
                };
                uint32_t z = begin(a->z, c->z, dz), u = begin(a->u, c->u, du), v = begin(a->v, c->v, dv);
                uint32_t *pixel = out.grid[y - out.first] + left;
                for (int i = left; i < right; ++i, ++pixel) {
                    uint32_t depth = (z >> 14) << 16;
                    if (depth > *pixel)
                        *pixel = depth | ((u >> 16) & 63) | ((v >> 10) & 0xfc0);
                    z += iz;
                    u += iu;
                    v += iv;
                }
            }
        };
        int mid = std::clamp(ceilPixel(b->y), y0, y2);
        half(a, b, y0, mid);
        half(b, c, mid, y2);
    }

  public:
    template <class Point>
    static void project(Point *points, const float *xyz, const float *uv, int count, const float *m) {
        for (int i = 0; i < count; ++i, xyz += 3, uv += 2) {
            auto dot = [&](int j) { return m[j] * xyz[0] + m[j + 4] * xyz[1] + m[j + 8] * xyz[2] + m[j + 12]; };
            float w = 1.f / dot(3);
            points[i] = {((dot(0) * w + 1) * width - 1.5f) * .5f, ((dot(1) * w + 1) * width - 1.5f) * .5f,
                         w * (65535.f * 16384.f), uv[0] * 4194304.f, uv[1] * 4194304.f};
        }
    }
    // Bitsets give each strip the exact original triangle order, without
    // copying three indices per tile or allocating linked lists in PSRAM.
    template <int MaxFaces> struct Bins {
        static constexpr int groups = (MaxFaces + 31) / 32;
        uint32_t bits[(width + rows - 1) / rows][groups];
        template <class Point> void build(const Point *p, const uint16_t *ix, int count) {
            std::memset(bits, 0, sizeof bits);
            for (int i = 0; i < count; ++i, ix += 3) {
                const auto &a = p[ix[0]], &b = p[ix[1]], &c = p[ix[2]];
                float det = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                if (det <= .00001f)
                    continue;
                int first = std::max(0, ceilPixel(std::min({a.y, b.y, c.y})));
                int end = std::min(width, ceilPixel(std::max({a.y, b.y, c.y})));
                if (first >= end)
                    continue;
                uint32_t bit = 1u << (i & 31);
                for (int j = first / rows; j <= (end - 1) / rows; ++j)
                    bits[j][i / 32] |= bit;
            }
        }
    };
    template <class Point, class Pair, int MaxFaces>
    static void draw(uint16_t *dst, int stride, int first, int end, const uint8_t *insets, const Point *points,
                     const uint16_t *ix, const Bins<MaxFaces> &bins, Row *grid, const Pair *palette) {
        for (int start = first / 2; start < end / 2; start += rows) {
            Surface out{grid, start, std::min(start + rows, end / 2)};
            std::memset(grid, 0, (out.end - start) * sizeof(Row));
            const auto &mask = bins.bits[start / rows];
            for (int g = 0; g < bins.groups; ++g) {
                uint32_t bits = mask[g];
                while (bits) {
                    int i = (g * 32 + __builtin_ctz(bits)) * 3;
                    triangle(out, points[ix[i]], points[ix[i + 1]], points[ix[i + 2]]);
                    bits &= bits - 1;
                }
            }
            for (int y = start; y < out.end; ++y) {
                auto *row = dst + (2 * y) * stride;
                int skip = insets ? std::min(insets[2 * y], insets[2 * y + 1]) / 2 : 0;
                const auto *samples = grid[y - start];
                if ((reinterpret_cast<uintptr_t>(row) & 3u) == 0 && !(stride & 1)) {
                    typedef uint32_t Word __attribute__((may_alias));
                    auto *hi = reinterpret_cast<Word *>(row);
                    auto *lo = reinterpret_cast<Word *>(row + stride);
                    for (int x = skip; x < width - skip; ++x) {
                        const auto &color = palette[samples[x] & 4095];
                        hi[x] = color.top;
                        lo[x] = color.bottom;
                    }
                } else {
                    for (int x = skip; x < width - skip; ++x) {
                        const auto &color = palette[samples[x] & 4095];
                        std::memcpy(row + 2 * x, &color.top, 4);
                        std::memcpy(row + stride + 2 * x, &color.bottom, 4);
                    }
                }
            }
        }
    }
};
} // namespace dial::halo
