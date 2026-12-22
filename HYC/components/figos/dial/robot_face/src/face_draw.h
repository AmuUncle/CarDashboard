/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* 1-bit graphics in an SSD1306 page buffer: the twin of js/draw.js.
 * fb[(y >> 3) * FACE_W + x], bit y & 7; v = 1 lights, v = 0 clears. */
#ifndef FACE_DRAW_H
#define FACE_DRAW_H

#include <math.h>
#include <stdint.h>
#include "face_presets.h"

/* Round half up, like Math.round in JS; roundf(-2.5) would give -3 */
static inline float face_rnd(float x) { return floorf(x + 0.5f); }

void face_px(uint8_t *fb, float x, float y, int v);
void face_hspan(uint8_t *fb, float y, float x0, float x1, int v);
void face_fill_round_rect(uint8_t *fb, float x, float y, float w, float h, float r, int v);
void face_fill_ellipse(uint8_t *fb, float cx, float cy, float rx, float ry, int v);
void face_fill_poly(uint8_t *fb, const float *pts, int n, int v); /* n <= 8 vertices */
void face_dot(uint8_t *fb, float x, float y, float r, int v);
void face_thick_line(uint8_t *fb, float x0, float y0, float x1, float y1, float r, int v);
void face_heart(uint8_t *fb, float cx, float cy, float s, int v);
void face_sprite(uint8_t *fb, const face_sprite_t *s, float x, float y, float alpha, int scale, int v);
void face_sprite_c(uint8_t *fb, const face_sprite_t *s, float cx, float cy, float alpha, int scale);
void face_hatch_ellipse(uint8_t *fb, float cx, float cy, float rx, float ry, int period);
float face_fade_in(float ph, float a, float b);

/* PLAN-022 stage 2: the primitives draw into an internal supersampled grid; these drive it. All
 * are no-ops while the grid is unallocated (a PSRAM shortage), so a caller must fall back. */
int face_hi_begin(void);                                  /* 1: the grid is live and cleared */
void face_hi_to_fb(uint8_t fb[FACE_FB_SIZE]);             /* grid -> 1 bpp SSD1306 page buffer */
void face_hi_to_cov(uint8_t cov[FACE_W * FACE_H]);        /* grid -> per-source-pixel coverage 0..16 */
void face_cov_release(void);                              /* free the grid when the dial is switched away */

#endif
