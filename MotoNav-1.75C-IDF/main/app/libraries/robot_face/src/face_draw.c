/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* 1-bit graphics straight into an SSD1306 page buffer. The algorithms match js/draw.js
 * pixel for pixel: tests/cross compares primitive frames byte for byte. */
#include "face_draw.h"

/* Shapes farther than four screens away are not drawn: garbage inputs (1e30, NaN) never reach
 * the int conversion, where overflow is undefined behavior */
#define LIM ((float)(4 * (FACE_W + FACE_H)))
#define NEAR(c) (fabsf(c) <= LIM)

/* 4x4 Bayer ordered dithering: the definition of the algorithm, not a tunable */
static const uint8_t BAYER[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

static void put(uint8_t *fb, int x, int y, int v)
{
    uint8_t *b = &fb[(y >> 3) * FACE_W + x];
    uint8_t bit = (uint8_t)(1u << (y & 7));
    if (v) *b |= bit; else *b &= (uint8_t)~bit;
}

void face_px(uint8_t *fb, float x, float y, int v)
{
    x = face_rnd(x); y = face_rnd(y);
    if (!(x >= 0.0f && x < (float)FACE_W && y >= 0.0f && y < (float)FACE_H)) return; /* also NaN */
    put(fb, (int)x, (int)y, v);
}

void face_hspan(uint8_t *fb, float y, float x0, float x1, int v)
{
    y = face_rnd(y);
    if (!(y >= 0.0f && y < (float)FACE_H)) return;
    float a = face_rnd(x0), b = face_rnd(x1);
    if (a < 0.0f) a = 0.0f;
    if (b > (float)(FACE_W - 1)) b = (float)(FACE_W - 1);
    if (!(a <= b)) return;
    for (int x = (int)a; x <= (int)b; x++) put(fb, x, (int)y, v);
}

void face_fill_round_rect(uint8_t *fb, float x, float y, float w, float h, float r, int v)
{
    if (!(NEAR(x) && NEAR(y) && NEAR(w) && NEAR(h))) return;
    x = face_rnd(x); y = face_rnd(y); w = face_rnd(w); h = face_rnd(h);
    if (!(w > 0.0f && h > 0.0f)) return;
    /* Explicit comparisons instead of fminf/fmaxf: NaN in r yields 0 identically in C and JS */
    if (!(r > 0.0f)) r = 0.0f;
    if (r > w / 2.0f) r = w / 2.0f;
    if (r > h / 2.0f) r = h / 2.0f;
    /* Rows off screen draw nothing, so the loop goes straight to the visible ones */
    int j0 = (int)fmaxf(0.0f, -y), j1 = (int)fminf(h, (float)FACE_H - y);
    for (int j = j0; j < j1; j++) {
        float fj = (float)j, ins = 0.0f;
        if (fj < r) {
            float d = r - fj - 0.5f;
            ins = r - sqrtf(fmaxf(0.0f, r * r - d * d));
        } else if (fj >= h - r) {
            float d = fj - (h - r) + 0.5f;
            ins = r - sqrtf(fmaxf(0.0f, r * r - d * d));
        }
        face_hspan(fb, y + fj, x + ins, x + w - 1.0f - ins, v);
    }
}

void face_fill_ellipse(uint8_t *fb, float cx, float cy, float rx, float ry, int v)
{
    if (!(rx > 0.0f && ry > 0.0f && NEAR(cx) && NEAR(cy) && NEAR(rx) && NEAR(ry))) return;
    int y0 = (int)fmaxf(0.0f, floorf(cy - ry)), y1 = (int)fminf((float)(FACE_H - 1), ceilf(cy + ry));
    for (int y = y0; y <= y1; y++) {
        float dy = ((float)y + 0.5f - cy) / ry;
        if (dy < -1.0f || dy > 1.0f) continue;
        float hw = rx * sqrtf(1.0f - dy * dy);
        if (hw < 0.5f) continue;
        face_hspan(fb, (float)y, cx - hw, cx + hw - 1.0f, v);
    }
}

void face_fill_poly(uint8_t *fb, const float *pts, int n, int v)
{
    if (n < 1 || n > 8) return;
    for (int i = 0; i < 2 * n; i++) if (!NEAR(pts[i])) return;
    float min_y = pts[1], max_y = pts[1];
    for (int i = 1; i < n; i++) {
        if (pts[2 * i + 1] < min_y) min_y = pts[2 * i + 1];
        if (pts[2 * i + 1] > max_y) max_y = pts[2 * i + 1];
    }
    int y0 = (int)fmaxf(0.0f, floorf(min_y)), y1 = (int)fminf((float)(FACE_H - 1), ceilf(max_y));
    float xs[8];
    for (int y = y0; y <= y1; y++) {
        float yc = (float)y + 0.5f;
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
        for (int k = 0; k + 1 < m; k += 2)
            face_hspan(fb, (float)y, ceilf(xs[k] - 0.5f), floorf(xs[k + 1] - 0.5f), v);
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

/* Ellipse hatching: diagonals spaced by period ("blush") */
void face_hatch_ellipse(uint8_t *fb, float cx, float cy, float rx, float ry, int period)
{
    if (!(rx > 0.0f && ry > 0.0f && period >= 1 && NEAR(cx) && NEAR(cy) && NEAR(rx) && NEAR(ry)))
        return;
    int y0 = (int)fmaxf(0.0f, floorf(cy - ry)), y1 = (int)fminf((float)(FACE_H - 1), ceilf(cy + ry));
    for (int y = y0; y <= y1; y++) {
        float dy = ((float)y + 0.5f - cy) / ry;
        if (dy < -1.0f || dy > 1.0f) continue;
        float hw = rx * sqrtf(1.0f - dy * dy);
        int a = (int)fmaxf(0.0f, face_rnd(cx - hw)), b = (int)fminf((float)(FACE_W - 1), face_rnd(cx + hw));
        for (int x = a; x <= b; x++)
            if ((((x - y) % period) + period) % period == 0) put(fb, x, y, 1);
    }
}

float face_fade_in(float ph, float a, float b)
{
    return ph < a ? ph / a : ph > b ? (1.0f - ph) / (1.0f - b) : 1.0f;
}
