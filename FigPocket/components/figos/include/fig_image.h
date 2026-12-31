// PLAN-015: raw bitmap drawing for figOS. The toolkit has no image API; these are the OS-level primitives the
// Cruise app uses to draw its background photographs and the over-speed red glow. They are public so an app can
// call them, but they write the frame through figOS's own raster (never the app's own framebuffer access).
// The built-in cruise backgrounds are 466x466 RGB888 (3 bytes/pixel, row-major, expanded from MotoNav's RGB565
// sources at build time); the user-uploaded buffer is still RGB565. The glow is a sequential RLE of [run-1][alpha].
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fig_nav.h"

/// The built-in cruise backgrounds and red glow, linked from EMBED_FILES (assets/images/*.bin). ESP-IDF names an
/// embedded file's symbol after its path; the asm labels bind these names (same mechanism as the fonts).
extern const uint8_t fig_image_cruise_bg0[] asm("_binary_cruise_bg0_bin_start");
extern const uint8_t fig_image_cruise_bg1[] asm("_binary_cruise_bg1_bin_start");
extern const uint8_t fig_image_cruise_glow[] asm("_binary_cruise_glow_bin_start");

/// Draw a w×h RGB565 image whose top-left is (x, y) in reference pixels, through the screen transform f, at alpha
/// 0…1. `token` identifies the image content for the frame hash (different images must pass different tokens so a
/// static background can still be skipped).
void fig_image_draw_rgb565(const fig_xf_t *f, const uint8_t *pixels, int w, int h, float x, float y, float alpha, int token);

/// Draw a w×h RGB888 image (3 bytes/pixel, row-major). For an identity transform with integer offsets and an opaque
/// image this is a row-wise memcpy; everything else falls back to the same transformed/blended path as RGB565.
/// `token` feeds the frame hash exactly as in fig_image_draw_rgb565().
void fig_image_draw_rgb888(const fig_xf_t *f, const uint8_t *pixels, int w, int h, float x, float y, float alpha, int token);

/// Draw a w×h RGBA8888 image (r,g,b,a bytes per pixel) through the screen transform at alpha 0…1. Used by the
/// MotoNav Dog dial's pre-expanded sprites. `token` feeds the frame hash.
void fig_image_draw_rgba8888(const fig_xf_t *f, const uint8_t *pixels, int w, int h, float x, float y, float alpha, int token);

/// Draw the sequential-RLE red glow (pure red, per-pixel alpha 0…255) over the frame. `token` likewise feeds the hash.
void fig_image_draw_glow_rle(const fig_xf_t *f, const uint8_t *rle, int segments, float x, float y, float alpha, int token);

/// Copy a caller-owned 466x466 RGB888 buffer (the user-uploaded background, committed to figstore and drawn from
/// fig_userbg's in-place flash map) into the frame.
void fig_image_draw_user(const fig_xf_t *f, const uint8_t *pixels, float x, float y, float alpha, int token);
