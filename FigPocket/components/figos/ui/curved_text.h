// (the OS's own side of fig_curved_text.h)
#pragma once
#include "fig_curved_text.h"

/// Each glyph's rotation and quarter-pixel position as a cache key: hits, misses, glyphs kept.
void ct_stats(int *hits, int *misses, int *kept);
/// PSRAM held by the curved-text rasteriser (font table, slot table and kept glyph bitmaps).
size_t ct_psram(void);
/// Drops every kept glyph (after a theme's font size changes).
void ct_flush(void);
