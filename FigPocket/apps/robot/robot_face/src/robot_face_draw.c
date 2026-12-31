/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Graphics for the robot face. PLAN-022 stage 2: the analytic fills (ellipse, rounded rectangle,
 * polygon) rasterise into an internal FACE_SS× supersampled grid and a box downsample turns that
 * grid into per-source-pixel coverage, so the round screen's magnified robot gets real edge
 * coverage instead of a hard pixel staircase. Pixel art (sprites, hatch, single points) stays
 * crisp because it fills whole source pixels. The primitives no longer write the caller's fb
 * directly: they draw into the supersampled grid, and face_render / face_render_cov convert it
 * at the end. The original SSD1306 1 bpp contract of face_render is preserved byte-for-shape. */
#include <string.h>
#include "face_draw.h"
#include "esp_heap_caps.h"

/* Supersampling factor per axis. 4×4 = 16 sub-samples a source pixel → 17 coverage levels. */
#define FACE_SS 4
#define FACE_HIW (FACE_W * FACE_SS)
#define FACE_HIH (FACE_H * FACE_SS)
#define FACE_HIB ((FACE_HIW * FACE_HIH) / 8)
#define FACE_SSN (FACE_SS * FACE_SS)

/* Shapes farther than four screens away are not drawn: garbage inputs (1e30, NaN) never reach
 * the int conversion, where overflow is undefined behavior */
#define LIM ((float)(4 * (FACE_W + FACE_H)))
#define NEAR(c) (fabsf(c) <= LIM)

/* 4x4 Bayer ordered dithering: the definition of the algorithm, not a tunable */
static const uint8_t BAYER[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

/* The supersampled 1 bpp grid (FACE_HIW×FACE_HIH bits, PSRAM). Lazily allocated by face_hi_begin;
 * when it is NULL every primitive is a no-op, so a PSRAM shortage yields a blank face rather than
 * a crash. Owned by this module; freed by face_cov_release when the dial is switched away. */
static uint8_t *s_hi;

int face_hi_begin(void)
{
    if (!s_hi) {
        s_hi = heap_caps_malloc(FACE_HIB, MALLOC_CAP_SPIRAM);
        if (!s_hi) return 0;
    }
    memset(s_hi, 0, FACE_HIB);
    return 1;
}

void face_cov_release(void)
{
    if (s_hi) { heap_caps_free(s_hi); s_hi = NULL; }
}

/* ---- low level: one hi-res bit, one whole source pixel (an SS×SS block) ---- */
static inline void hi_set(int x, int y, int v)
{
    if (!s_hi || (unsigned)x >= (unsigned)FACE_HIW || (unsigned)y >= (unsigned)FACE_HIH) return;
    int b = y * FACE_HIW + x;
    uint8_t *p = &s_hi[b >> 3];
    uint8_t m = (uint8_t)(1u << (b & 7));
    if (v) *p |= m; else *p &= (uint8_t)~m;
}

static inline int hi_get(int x, int y)
{
    if (!s_hi || (unsigned)x >= (unsigned)FACE_HIW || (unsigned)y >= (unsigned)FACE_HIH) return 0;
    int b = y * FACE_HIW + x;
    return (s_hi[b >> 3] >> (b & 7)) & 1;
}

/* Light/clear one whole source pixel: the crisp pixel-art path (points, spans, sprites, hatch). */
static void hi_block(int lx, int ly, int v)
{
    if (!s_hi || (unsigned)lx >= (unsigned)FACE_W || (unsigned)ly >= (unsigned)FACE_H) return;
    int bx = lx * FACE_SS, by = ly * FACE_SS;
    for (int dy = 0; dy < FACE_SS; dy++)
        for (int dx = 0; dx < FACE_SS; dx++)
            hi_set(bx + dx, by + dy, v);
}

/* Fill a run of one hi-res row, inclusive [cx0, cx1]; clamped. */
static void hi_row(int cy, int cx0, int cx1, int v)
{
    if (!s_hi || cy < 0 || cy >= FACE_HIH) return;
    if (cx0 < 0) cx0 = 0;
    if (cx1 >= FACE_HIW) cx1 = FACE_HIW - 1;
    for (int cx = cx0; cx <= cx1; cx++) hi_set(cx, cy, v);
}

/* ---- public primitives: all draw into the supersampled grid; fb is vestigial ---- */

void face_px(uint8_t *fb, float x, float y, int v)
{
    (void)fb;
    x = face_rnd(x); y = face_rnd(y);
    if (!(x >= 0.0f && x < (float)FACE_W && y >= 0.0f && y < (float)FACE_H)) return; /* also NaN */
    hi_block((int)x, (int)y, v);
}

void face_hspan(uint8_t *fb, float y, float x0, float x1, int v)
{
    (void)fb;
    y = face_rnd(y);
    if (!(y >= 0.0f && y < (float)FACE_H)) return;
    float a = face_rnd(x0), b = face_rnd(x1);
    if (a < 0.0f) a = 0.0f;
    if (b > (float)(FACE_W - 1)) b = (float)(FACE_W - 1);
    if (!(a <= b)) return;
    for (int x = (int)a; x <= (int)b; x++) hi_block(x, (int)y, v);
}

/* Anti-aliased rounded rectangle: region [x, x+w)×[y, y+h) with corner radius r, sampled at
 * sub-pixel resolution so the rounded corners and any non-integer placement get true coverage. */
void face_fill_round_rect(uint8_t *fb, float x, float y, float w, float h, float r, int v)
{
    (void)fb;
    if (!s_hi || !(NEAR(x) && NEAR(y) && NEAR(w) && NEAR(h))) return;
    x = face_rnd(x); y = face_rnd(y); w = face_rnd(w); h = face_rnd(h);
    if (!(w > 0.0f && h > 0.0f)) return;
    if (!(r > 0.0f)) r = 0.0f;
    if (r > w / 2.0f) r = w / 2.0f;
    if (r > h / 2.0f) r = h / 2.0f;
    int cy0 = (int)fmaxf(0.0f, floorf(y * FACE_SS));
    int cy1 = (int)fminf((float)FACE_HIH, ceilf((y + h) * FACE_SS));
    const float inv = 1.0f / (float)FACE_SS;
    for (int cy = cy0; cy < cy1; cy++) {
        float fy = ((float)cy + 0.5f) * inv - y;                 /* row offset in [0, h) */
        if (fy < 0.0f || fy >= h) continue;
        float ins = 0.0f;
        if (fy < r) {
            float d = r - fy;
            ins = r - sqrtf(fmaxf(0.0f, r * r - d * d));
        } else if (fy >= h - r) {
            float d = fy - (h - r);
            ins = r - sqrtf(fmaxf(0.0f, r * r - d * d));
        }
        float xa = x + ins, xb = x + w - ins;
        if (!(xa <= xb)) continue;
        int cx0 = (int)ceilf(xa * FACE_SS - 0.5f);
        int cx1 = (int)floorf(xb * FACE_SS - 0.5f);
        hi_row(cy, cx0, cx1, v);
    }
}

/* Anti-aliased ellipse: inside where ((Lx-cx)/rx)² + ((Ly-cy)/ry)² <= 1, sampled on the grid. */
void face_fill_ellipse(uint8_t *fb, float cx, float cy, float rx, float ry, int v)
{
    (void)fb;
    if (!s_hi || !(rx > 0.0f && ry > 0.0f && NEAR(cx) && NEAR(cy) && NEAR(rx) && NEAR(ry))) return;
    int y0 = (int)fmaxf(0.0f, floorf((cy - ry) * FACE_SS));
    int y1 = (int)fminf((float)FACE_HIH, ceilf((cy + ry) * FACE_SS));
    const float inv = 1.0f / (float)FACE_SS;
    for (int hy = y0; hy < y1; hy++) {
        float Ly = ((float)hy + 0.5f) * inv;
        float dy = (Ly - cy) / ry;
        if (dy <= -1.0f || dy >= 1.0f) continue;
        float hw = rx * sqrtf(1.0f - dy * dy);
        if (hw <= 0.0f) continue;
        int cx0 = (int)ceilf((cx - hw) * FACE_SS - 0.5f);
        int cx1 = (int)floorf((cx + hw) * FACE_SS - 0.5f);
        hi_row(hy, cx0, cx1, v);
    }
}

/* Anti-aliased polygon (n <= 8 vertices): even-odd scanline fill at sub-pixel resolution. */
void face_fill_poly(uint8_t *fb, const float *pts, int n, int v)
{
    (void)fb;
    if (!s_hi || n < 1 || n > 8) return;
    for (int i = 0; i < 2 * n; i++) if (!NEAR(pts[i])) return;
    float min_y = pts[1], max_y = pts[1];
    for (int i = 1; i < n; i++) {
        if (pts[2 * i + 1] < min_y) min_y = pts[2 * i + 1];
        if (pts[2 * i + 1] > max_y) max_y = pts[2 * i + 1];
    }
    int y0 = (int)fmaxf(0.0f, floorf(min_y * FACE_SS));
    int y1 = (int)fminf((float)FACE_HIH, ceilf(max_y * FACE_SS));
    const float inv = 1.0f / (float)FACE_SS;
    float xs[8];
    for (int hy = y0; hy < y1; hy++) {
        float yc = ((float)hy + 0.5f) * inv;
        int m = 0;
        for (int i = 0; i < n; i++) {
            int j = (i + 1) % n;
            float ax = pts[2 * i], ay = pts[2 * i + 1], bx = pts[2 * j], by = pts[2 * j + 1];
            if ((ay <= yc && by > yc) || (by <= yc && ay > yc)) {
                float x = ax + (yc - ay) / (by - ay) * (bx - ax);
                int k = m++;
                while (k > 0 && xs[k - 1] > x) { xs[k] = xs[k - 1]; k--; }
                xs[k] = x;
            }
        }
        for (int k = 0; k + 1 < m; k += 2) {
            int cx0 = (int)ceilf(xs[k] * FACE_SS - 0.5f);
            int cx1 = (int)floorf(xs[k + 1] * FACE_SS - 0.5f);
            hi_row(hy, cx0, cx1, v);
        }
    }
}

void face_dot(uint8_t *fb, float x, float y, float r, int v)
{
    face_fill_ellipse(fb, x, y, r, r, v);
}

void face_thick_line(uint8_t *fb, float x0, float y0, float x1, float y1, float r, int v)
{
    if (!(NEAR(x0) && NEAR(y0) && NEAR(x1) && NEAR(y1))) return;
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    int n = (int)ceilf(len * FACE_P.draw.thick_line_density) + 1;
    for (int i = 0; i <= n; i++)
        face_dot(fb, x0 + dx * (float)i / (float)n, y0 + dy * (float)i / (float)n, r, v);
}

void face_heart(uint8_t *fb, float cx, float cy, float s, int v)
{
    const face_p_shapes_heart_t *P = &FACE_P.shapes.heart;
    face_fill_ellipse(fb, cx - s * P->lobe_x, cy - s * P->lobe_y, s * P->lobe_r, s * P->lobe_r, v);
    face_fill_ellipse(fb, cx + s * P->lobe_x, cy - s * P->lobe_y, s * P->lobe_r, s * P->lobe_r, v);
    float tri[6] = { cx - s * P->tri_x, cy - s * P->tri_y, cx + s * P->tri_x, cy - s * P->tri_y,
                     cx, cy + s * P->tip };
    face_fill_poly(fb, tri, 3, v);
}

void face_sprite(uint8_t *fb, const face_sprite_t *s, float x, float y, float alpha, int scale, int v)
{
    if (!(NEAR(x) && NEAR(y))) return;
    int ix = (int)face_rnd(x), iy = (int)face_rnd(y);
    for (int j = 0; j < s->h; j++) {
        for (int i = 0; i < s->w; i++) {
            if (!((s->rows[j] >> i) & 1u)) continue;
            for (int sy = 0; sy < scale; sy++) {
                for (int sx = 0; sx < scale; sx++) {
                    int X = ix + i * scale + sx, Y = iy + j * scale + sy;
                    /* (unsigned) & 3 gives the same low bits as for negative numbers in JS */
                    if (alpha < 1.0f &&
                        (float)BAYER[((unsigned)Y & 3u) * 4u + ((unsigned)X & 3u)] >= alpha * 16.0f)
                        continue;
                    face_px(fb, (float)X, (float)Y, v);
                }
            }
        }
    }
}

void face_sprite_c(uint8_t *fb, const face_sprite_t *s, float cx, float cy, float alpha, int scale)
{
    face_sprite(fb, s, cx - (float)(s->w * scale) / 2.0f, cy - (float)(s->h * scale) / 2.0f,
                alpha, scale, 1);
}

/* Ellipse hatching: diagonals spaced by period ("blush"). Kept hard (it is an intentional dither). */
void face_hatch_ellipse(uint8_t *fb, float cx, float cy, float rx, float ry, int period)
{
    (void)fb;
    if (!s_hi || !(rx > 0.0f && ry > 0.0f && period >= 1 && NEAR(cx) && NEAR(cy) && NEAR(rx) && NEAR(ry)))
        return;
    int y0 = (int)fmaxf(0.0f, floorf(cy - ry)), y1 = (int)fminf((float)(FACE_H - 1), ceilf(cy + ry));
    for (int y = y0; y <= y1; y++) {
        float dy = ((float)y + 0.5f - cy) / ry;
        if (dy < -1.0f || dy > 1.0f) continue;
        float hw = rx * sqrtf(1.0f - dy * dy);
        int a = (int)fmaxf(0.0f, face_rnd(cx - hw)), b = (int)fminf((float)(FACE_W - 1), face_rnd(cx + hw));
        for (int x = a; x <= b; x++)
            if ((((x - y) % period) + period) % period == 0) hi_block(x, y, 1);
    }
}

/* ---- conversions out of the supersampled grid ---- */

/* 1 bpp SSD1306 page buffer: a source pixel lights when at least half its sub-samples are set. */
void face_hi_to_fb(uint8_t fb[FACE_FB_SIZE])
{
    if (!s_hi) return;
    memset(fb, 0, FACE_FB_SIZE);
    for (int y = 0; y < FACE_H; y++) {
        for (int x = 0; x < FACE_W; x++) {
            int cnt = 0;
            int bx = x * FACE_SS, by = y * FACE_SS;
            for (int dy = 0; dy < FACE_SS; dy++)
                for (int dx = 0; dx < FACE_SS; dx++)
                    cnt += hi_get(bx + dx, by + dy);
            if (cnt >= FACE_SSN / 2)
                fb[(y >> 3) * FACE_W + x] |= (uint8_t)(1u << (y & 7));
        }
    }
}

/* Per-source-pixel coverage, 0..FACE_SSN. This is what the round-screen dial alpha-blends. */
void face_hi_to_cov(uint8_t cov[FACE_W * FACE_H])
{
    if (!s_hi) return;
    for (int y = 0; y < FACE_H; y++) {
        for (int x = 0; x < FACE_W; x++) {
            int cnt = 0;
            int bx = x * FACE_SS, by = y * FACE_SS;
            for (int dy = 0; dy < FACE_SS; dy++)
                for (int dx = 0; dx < FACE_SS; dx++)
                    cnt += hi_get(bx + dx, by + dy);
            cov[y * FACE_W + x] = (uint8_t)cnt;
        }
    }
}

float face_fade_in(float ph, float a, float b)
{
    return ph < a ? ph / a : ph > b ? (1.0f - ph) / (1.0f - b) : 1.0f;
}
