// PLAN-015: raw bitmap drawing. fig_gfx.h is the public toolkit; this file is beside gfx.c so it can use the
// private raster (gfx_rgb / gfx_over / gfx_touch / gfx_hash_f). Pixels are written through gfx_over so they blend
// with whatever is already on the frame, exactly like the toolkit's shapes; an opaque image takes the direct RGB888
// path instead, since blending 1.0 over the frame is a copy.
#include "fig_image.h"

#include <math.h>
#include <string.h>

#include "fig_gfx.h"
#include "gfx.h"

// RGB565 (5-6-5) to 8-bit, with the top bits replicated into the low bits (the usual exact expansion).
static inline uint8_t r5(uint16_t p) { uint8_t v = (p >> 11) & 0x1F; return (uint8_t)((v << 3) | (v >> 2)); }
static inline uint8_t g6(uint16_t p) { uint8_t v = (p >> 5) & 0x3F; return (uint8_t)((v << 2) | (v >> 4)); }
static inline uint8_t b5(uint16_t p) { uint8_t v = p & 0x1F; return (uint8_t)((v << 3) | (v >> 2)); }

/// The frame clip in panel pixels, and the image rows/columns that can land inside it. Without this, a retained
/// frame's small moving box still scans all 466×466 source pixels (and used to call gfx_over for every one).
static void image_clip(const fig_xf_t *f, float x, float y, int w, int h,
                       int *cx0, int *cy0, int *cx1, int *cy1,
                       int *col0, int *col1, int *row0, int *row1)
{
    if (!gfx__frame_clip_px(cx0, cy0, cx1, cy1)) {
        *cx0 = 0; *cy0 = 0; *cx1 = FIG_W; *cy1 = FIG_H;
    }
    float k = f->k > 0.001f ? f->k : 1.0f;
    float rx0 = gfx_ref((float)*cx0), rx1 = gfx_ref((float)*cx1);
    float ry0 = gfx_ref((float)*cy0), ry1 = gfx_ref((float)*cy1);
    // FIG_X/FIG_Y: ref = C + t + (p - C) * k; invert it, with one pixel of slack for the +0.5 rounding below.
    float u0 = FIG_REF_C + (rx0 - FIG_REF_C - f->tx) / k - x;
    float u1 = FIG_REF_C + (rx1 - FIG_REF_C - f->tx) / k - x;
    float v0 = FIG_REF_C + (ry0 - FIG_REF_C - f->ty) / k - y;
    float v1 = FIG_REF_C + (ry1 - FIG_REF_C - f->ty) / k - y;
    *col0 = (int)floorf(u0) - 1; if (*col0 < 0) *col0 = 0;
    *col1 = (int)ceilf(u1) + 1;  if (*col1 > w) *col1 = w;
    *row0 = (int)floorf(v0) - 1; if (*row0 < 0) *row0 = 0;
    *row1 = (int)ceilf(v1) + 1;  if (*row1 > h) *row1 = h;
    if (*col1 < *col0) *col1 = *col0;
    if (*row1 < *row0) *row1 = *row0;
}

void fig_image_draw_rgb565(const fig_xf_t *f, const uint8_t *pixels, int w, int h, float x, float y, float alpha, int token)
{
    const float harg[9] = { (float)token, x, y, alpha, (float)w, (float)h, f->k, f->tx, f->ty };
    gfx_hash_f(210, harg, 9);
    if (gfx_probing() || !pixels || alpha <= 0) return;

    // The image content is constant for a token, so hash only the token and transform above; hold the per-pixel
    // hash that gfx_over would otherwise add 217k times (see gfx_hash_hold in gfx.h).
    int cx0, cy0, cx1, cy1, col0, col1, row0, row1;
    image_clip(f, x, y, w, h, &cx0, &cy0, &cx1, &cy1, &col0, &col1, &row0, &row1);
    if (col0 >= col1 || row0 >= row1) return;

    gfx_hash_hold(true);
    bool opaque = alpha >= 0.996f;
    uint8_t *fb = gfx_rgb();
    // PLAN-023: like the RGB888 memcpy path, an RGB565 image drawn through an identity transform at integer x/y
    // needs no per-pixel FIG_X/FIG_Y or bounds test - it is a row-wise 565->888 expand. This keeps the picker's 1:1
    // bank thumbnail blit off the transformed path (the transform path is what forced the picker to text-only).
    bool identity = f->k == 1.0f && f->tx == 0.0f && f->ty == 0.0f && floorf(x) == x && floorf(y) == y;
    if (opaque && identity) {
        int raw_x0 = (int)x + col0;
        int px0 = raw_x0, px1 = (int)x + col1;
        if (px0 < cx0) px0 = cx0;
        if (px1 > cx1) px1 = cx1;
        int n = px1 - px0;
        int skip = px0 - raw_x0;                        // source columns dropped by the clip
        for (int row = row0; row < row1 && n > 0; row++) {
            int py = (int)y + row;
            if (py < cy0 || py >= cy1) continue;
            const uint16_t *src = (const uint16_t *)(pixels + (size_t)row * w * 2) + col0 + skip;
            uint8_t *dst = fb + ((size_t)py * FIG_W + px0) * 3;
            for (int c = 0; c < n; c++, dst += 3) {
                uint16_t p = src[c];
                dst[0] = r5(p); dst[1] = g6(p); dst[2] = b5(p);
            }
        }
    } else {
    for (int row = row0; row < row1; row++) {
        int py = (int)(FIG_Y(f, y + row) + 0.5f);
        if (py < cy0 || py >= cy1) continue;
        const uint16_t *src = (const uint16_t *)(pixels + (size_t)row * w * 2);
        uint8_t *dst = fb + (size_t)py * FIG_W * 3;
        for (int col = col0; col < col1; col++) {
            int px = (int)(FIG_X(f, x + col) + 0.5f);
            if (px < cx0 || px >= cx1) continue;
            uint16_t p = src[col];
            if (opaque) {
                uint8_t *d = dst + (size_t)px * 3;
                d[0] = r5(p); d[1] = g6(p); d[2] = b5(p);
            } else {
                gfx_over(px, py, r5(p) / 255.0f, g6(p) / 255.0f, b5(p) / 255.0f, alpha);
            }
        }
    }
    }
    gfx_hash_hold(false);
    gfx_touch((int)(FIG_X(f, x) - 1), (int)(FIG_Y(f, y) - 1),
              (int)(FIG_X(f, x + w) + 1), (int)(FIG_Y(f, y + h) + 1));
}

void fig_image_draw_rgb888(const fig_xf_t *f, const uint8_t *pixels, int w, int h, float x, float y, float alpha, int token)
{
    const float harg[9] = { (float)token, x, y, alpha, (float)w, (float)h, f->k, f->tx, f->ty };
    gfx_hash_f(211, harg, 9);
    if (gfx_probing() || !pixels || alpha <= 0) return;

    int cx0, cy0, cx1, cy1, col0, col1, row0, row1;
    image_clip(f, x, y, w, h, &cx0, &cy0, &cx1, &cy1, &col0, &col1, &row0, &row1);
    if (col0 >= col1 || row0 >= row1) return;

    gfx_hash_hold(true);
    bool opaque = alpha >= 0.996f;
    bool identity = f->k == 1.0f && f->tx == 0.0f && f->ty == 0.0f && floorf(x) == x && floorf(y) == y;
    uint8_t *fb = gfx_rgb();
    if (opaque && identity) {
        // One memcpy per row: no RGB565 expansion, no per-pixel FIG_X/FIG_Y, no bounds test.
        int raw_x0 = (int)x + col0;
        int px0 = raw_x0, px1 = (int)x + col1;
        if (px0 < cx0) px0 = cx0;
        if (px1 > cx1) px1 = cx1;
        int n = px1 - px0;
        int skip = px0 - raw_x0;                        // source columns dropped by the clip
        for (int row = row0; row < row1 && n > 0; row++) {
            int py = (int)y + row;
            if (py < cy0 || py >= cy1) continue;
            const uint8_t *src = pixels + ((size_t)row * w + col0 + skip) * 3;
            uint8_t *dst = fb + ((size_t)py * FIG_W + px0) * 3;
            memcpy(dst, src, (size_t)n * 3);
        }
    } else {
        // Transformed or translucent: same path as the RGB565 version, but the source is already RGB888.
        for (int row = row0; row < row1; row++) {
            int py = (int)(FIG_Y(f, y + row) + 0.5f);
            if (py < cy0 || py >= cy1) continue;
            const uint8_t *src = pixels + (size_t)row * w * 3;
            uint8_t *dst = fb + (size_t)py * FIG_W * 3;
            for (int col = col0; col < col1; col++) {
                int px = (int)(FIG_X(f, x + col) + 0.5f);
                if (px < cx0 || px >= cx1) continue;
                const uint8_t *s = src + (size_t)col * 3;
                if (opaque) {
                    uint8_t *d = dst + (size_t)px * 3;
                    d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
                } else {
                    gfx_over(px, py, s[0] / 255.0f, s[1] / 255.0f, s[2] / 255.0f, alpha);
                }
            }
        }
    }
    gfx_hash_hold(false);
    // image_clip() already narrowed the work to this box. Touching the whole image would register a raw box in a
    // retained frame, making gfx_end() clear everything outside the clip for no reason.
    gfx_touch(cx0, cy0, cx1, cy1);
}

void fig_image_draw_user(const fig_xf_t *f, const uint8_t *pixels, float x, float y, float alpha, int token)
{
    // fig_userbg expands the app's RGB565 upload to RGB888 once at commit, so a user background draws on the
    // same row-wise memcpy fast path as the built-in ones.
    fig_image_draw_rgb888(f, pixels, 466, 466, x, y, alpha, token);
}

void fig_image_draw_rgba8888(const fig_xf_t *f, const uint8_t *pixels, int w, int h, float x, float y, float alpha, int token)
{
    const float harg[9] = { (float)token, x, y, alpha, (float)w, (float)h, f->k, f->tx, f->ty };
    gfx_hash_f(212, harg, 9);
    if (gfx_probing() || !pixels || alpha <= 0) return;

    int cx0, cy0, cx1, cy1, col0, col1, row0, row1;
    image_clip(f, x, y, w, h, &cx0, &cy0, &cx1, &cy1, &col0, &col1, &row0, &row1);
    if (col0 >= col1 || row0 >= row1) return;

    gfx_hash_hold(true);
    for (int row = row0; row < row1; row++) {
        int py = (int)(FIG_Y(f, y + row) + 0.5f);
        if (py < cy0 || py >= cy1) continue;
        const uint8_t *src = pixels + ((size_t)row * w + col0) * 4;
        for (int col = col0; col < col1; col++, src += 4) {
            int px = (int)(FIG_X(f, x + col) + 0.5f);
            if (px < cx0 || px >= cx1 || src[3] == 0) continue;
            gfx_over(px, py, src[0] / 255.0f, src[1] / 255.0f, src[2] / 255.0f, alpha * src[3] / 255.0f);
        }
    }
    gfx_hash_hold(false);
    gfx_touch(cx0, cy0, cx1, cy1);
}

void fig_image_draw_glow_rle(const fig_xf_t *f, const uint8_t *rle, int segments, float x, float y, float alpha, int token)
{
    const float harg[8] = { (float)token, x, y, alpha, (float)segments, f->k, f->tx, f->ty };
    gfx_hash_f(211, harg, 8);
    if (gfx_probing() || !rle || alpha <= 0) return;

    int cx0, cy0, cx1, cy1, col0, col1, row0, row1;
    image_clip(f, x, y, 466, 466, &cx0, &cy0, &cx1, &cy1, &col0, &col1, &row0, &row1);
    (void)col0; (void)col1; (void)row0; (void)row1;

    gfx_hash_hold(true);                                // token and transform hashed above; suppress per-pixel hash
    int img_x = 0, img_y = 0;                           // pixel index within the 466x466 image
    for (int s = 0; s < segments; s++) {
        int run = rle[2 * s] + 1;                       // stored is run-1
        float a = (rle[2 * s + 1] / 255.0f) * alpha;
        if (!(a > 0)) {                                 // skip a whole transparent run without touching its pixels
            img_x += run;
            img_y += img_x / 466;
            img_x %= 466;
            continue;
        }
        for (int k = 0; k < run; k++) {
            int px = (int)(FIG_X(f, x + img_x) + 0.5f), py = (int)(FIG_Y(f, y + img_y) + 0.5f);
            if (px >= cx0 && px < cx1 && py >= cy0 && py < cy1)
                gfx_over(px, py, 1.0f, 0.0f, 0.0f, a);  // pure red (255,0,0) in the source
            if (++img_x >= 466) { img_x = 0; img_y++; }
        }
    }
    gfx_hash_hold(false);
    gfx_touch((int)(FIG_X(f, x) - 1), (int)(FIG_Y(f, y) - 1),
              (int)(FIG_X(f, x + 466) + 1), (int)(FIG_Y(f, y + 466) + 1));
}
