// Cruise launcher artwork: a road with a chevron, drawn from figOS theme roles so it works at every panel size.
#include "cruise.h"

void cruise_draw_icon(const fig_xf_t *f, float a, float cx, float cy, float size)
{
    const fig_theme_t *th = fig_theme();
    fig_circle(f, cx, cy, size / 2, th->primaryContainer, a);

    float w = 2.0f * f->k;
    fig_gfx_line(FIG_X(f, cx - 12), FIG_Y(f, cy - 20), FIG_X(f, cx - 12), FIG_Y(f, cy + 20), w, th->primary, a);
    fig_gfx_line(FIG_X(f, cx + 12), FIG_Y(f, cy - 20), FIG_X(f, cx + 12), FIG_Y(f, cy + 20), w, th->primary, a);
    float chevron[6] = {
        FIG_X(f, cx - 12), FIG_Y(f, cy - 2),
        FIG_X(f, cx),      FIG_Y(f, cy - 14),
        FIG_X(f, cx + 12), FIG_Y(f, cy - 2),
    };
    fig_gfx_polyline(chevron, 3, w, th->onPrimaryContainer, a);
}
