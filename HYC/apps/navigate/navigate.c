// Navigate (PLAN-025 阶段A): a minimal turn-by-turn HUD. Four elements and nothing more — a vector maneuver arrow
// (rotated from one canonical up-arrow by the direction angle), the distance to the maneuver, the next road name
// (read from fig_cruise's #CN), and a whole-route trip line (#NA). The background and the arrow are the still part
// (.draw): they change only when a new maneuver or the arrive/placeholder state arrives, so the frame keeps its hash
// and the panel retains them. The three text values change about once a second, so they live in .draw_moving with
// their own small boxes. No map, no PSRAM, no allocation.
#include "navigate.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define NAV_ARROW_CX 233.0f        // the arrow's centre in the 466 reference space
#define NAV_ARROW_CY 150.0f
#define NAV_NUM_CY   270.0f        // the big distance number
#define NAV_UNIT_CY  318.0f        // its unit (km / m)
#define NAV_ROAD_CY  364.0f        // the next road name
#define NAV_TRIP_CY  416.0f        // the whole-route trip line

static const fig_screen_t MAIN;

// ---------- small helpers ----------

static int utf8_next(const char *s, int i)
{
    unsigned char c = (unsigned char)s[i];
    if (!c) return i;
    if (c < 0x80) return i + 1;
    if ((c & 0xE0) == 0xC0) return i + 2;
    if ((c & 0xF0) == 0xE0) return i + 3;
    return i + 4;
}

/// The widest whole-character prefix of s no wider than max_w (bytes consumed).
static int prefix_bytes(const fig_text_style_t *st, const char *s, float max_w)
{
    int i = 0;
    if (max_w <= 0) return 0;
    while (s[i]) {
        int j = utf8_next(s, i);
        if (fig_text_width_n(st, s, j) > max_w) break;
        i = j;
    }
    return i;
}

/// Half the glass's width at a reference y, so a centred line stays inside the round screen.
static float chord_half(float y)
{
    float dy = y - FIG_REF_C, v = FIG_REF_C * FIG_REF_C - dy * dy;
    return v < 0 ? 0 : sqrtf(v);
}

// ---------- the still part: background, arrow, placeholder ----------

// The maneuver arrows are drawn like Amap's: a thick rounded shaft (a stem that elbows into the turn, or a hook for
// the u-turn) closed by a filled triangular head — built per direction code from geometry, not one straight arrow
// spun around. fig_gfx_polyline gives the round elbow joins. Every point is in the 466 reference space, mapped through
// f (FIG_X/FIG_Y) with the stroke width scaled by f->k.

// Stroke a reference-space shaft (up to 12 points) through the transform, round joins.
static void stroke_shaft(const fig_xf_t *f, float a, fig_color_t c, const float *p, int n, float w)
{
    float q[2 * 12];
    if (n > 12) n = 12;
    for (int i = 0; i < n; i++) { q[2 * i] = FIG_X(f, p[2 * i]); q[2 * i + 1] = FIG_Y(f, p[2 * i + 1]); }
    fig_gfx_polyline(q, n, w * f->k, c, a);              // figos-lint: allow (through FIG_X/FIG_Y and f->k)
}

// A filled arrowhead whose apex sits `len` ahead of the shaft end (ex, ey), pointing along (dx, dy) (reference space).
static void draw_head(const fig_xf_t *f, float a, fig_color_t c, float ex, float ey, float dx, float dy, float len, float hw)
{
    float l = sqrtf(dx * dx + dy * dy);
    if (l < 1e-4f) { dx = 0.0f; dy = -1.0f; l = 1.0f; }  // degenerate: point up
    dx /= l; dy /= l;
    float px = -dy, py = dx;                             // perpendicular across the head's base
    float tri[6] = {
        FIG_X(f, ex + dx * len),       FIG_Y(f, ey + dy * len),
        FIG_X(f, ex + px * hw),        FIG_Y(f, ey + py * hw),
        FIG_X(f, ex - px * hw),        FIG_Y(f, ey - py * hw),
    };
    fig_gfx_fill_poly(tri, 3, c, a);                     // figos-lint: allow (through FIG_X/FIG_Y)
}

static void draw_arrow(const fig_xf_t *f, float a, const fig_guidance_t *g)
{
    const fig_theme_t *th = fig_theme();
    fig_color_t c = th->primary;
    float cx = NAV_ARROW_CX, cy = NAV_ARROW_CY;

    // Arrive: a destination mark (a ring with a dot) instead of a turning arrow.
    if (!strcmp(g->dir, "A")) {
        fig_circle(f, cx, cy, 48, c, a);
        fig_circle(f, cx, cy, 34, fig_color_dim(th->onSurface, 0.05f), a);   // punch the ring, matching the backdrop
        fig_circle(f, cx, cy, 15, c, a);
        return;
    }

    const float W = 28.0f, HL = 34.0f, HW = 31.0f;       // shaft width, head length, head half-width (reference px)
    float yB = cy + 62.0f, yE = cy - 24.0f;              // the stem's base (bottom) and its elbow height

    if (!strcmp(g->dir, "L")) {                          // up, then a hard left
        float p[] = { cx, yB, cx, yE, cx - 52.0f, yE };
        stroke_shaft(f, a, c, p, 3, W);
        draw_head(f, a, c, p[4], p[5], -1.0f, 0.0f, HL, HW);
    } else if (!strcmp(g->dir, "R")) {                   // up, then a hard right
        float p[] = { cx, yB, cx, yE, cx + 52.0f, yE };
        stroke_shaft(f, a, c, p, 3, W);
        draw_head(f, a, c, p[4], p[5], 1.0f, 0.0f, HL, HW);
    } else if (!strcmp(g->dir, "SL")) {                  // a shallow bend to the upper-left
        float p[] = { cx, yB, cx, cy + 4.0f, cx - 42.0f, cy - 46.0f };
        stroke_shaft(f, a, c, p, 3, W);
        draw_head(f, a, c, p[4], p[5], -42.0f, -50.0f, HL, HW);
    } else if (!strcmp(g->dir, "SR")) {                  // a shallow bend to the upper-right
        float p[] = { cx, yB, cx, cy + 4.0f, cx + 42.0f, cy - 46.0f };
        stroke_shaft(f, a, c, p, 3, W);
        draw_head(f, a, c, p[4], p[5], 42.0f, -50.0f, HL, HW);
    } else if (!strcmp(g->dir, "U")) {                   // up the right stem, a hook over the top, down, head pointing down
        float r = 32.0f, uy = cy - 16.0f;
        float p[2 * 12]; int n = 0;
        p[n++] = cx + r; p[n++] = yB;                    // base of the right stem
        p[n++] = cx + r; p[n++] = uy;                    // where the hook begins
        for (int i = 1; i < 8; i++) {                    // the top arc, sampled (first point already placed)
            float ang = (float)i / 7.0f * FIG_PI;
            p[n++] = cx + r * cosf(ang);
            p[n++] = uy - r * sinf(ang);
        }
        p[n++] = cx - r; p[n++] = uy + 40.0f;            // down the left stem
        stroke_shaft(f, a, c, p, n / 2, W);              // n counts coordinates; stroke_shaft wants points
        draw_head(f, a, c, p[n - 2], p[n - 1], 0.0f, 1.0f, HL, HW);
    } else {                                             // "S" and anything else: straight ahead
        float p[] = { cx, yB, cx, cy - 30.0f };
        stroke_shaft(f, a, c, p, 2, W);
        draw_head(f, a, c, p[2], p[3], 0.0f, -1.0f, HL, HW);
    }
}

static void main_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, fig_color_dim(th->onSurface, 0.05f), a);   // the dark round backdrop
    const fig_guidance_t *g = fig_guidance_now();
    if (fig_guidance_active() && g) {
        draw_arrow(f, a, g);
    } else {                                                            // no live session: a quiet placeholder
        fig_icon(f, FIG_ICON_LOCATION, FIG_REF_C, 150, FIG_ICON_SIZE_XL, th->onSurfaceVariant, a * 0.5f);
        fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待导航", f, FIG_REF_C, 250, th->onSurfaceVariant, a * 0.7f);
    }
}

// ---------- the values that change with the phone, and their boxes ----------

static void fmt_dist(int d, char *num, size_t nsz, const char **unit)
{
    if (d < 0) d = 0;   // a distance is never negative; clamping also bounds the %d width
    if (d >= 1000) { snprintf(num, nsz, "%.1f", d / 1000.0); *unit = "km"; }
    else { snprintf(num, nsz, "%d", d); *unit = "m"; }
}

// A centred line, clipped to the round glass with an ellipsis if it is too wide. Widths are compared in reference
// pixels (fig_text_mid scales by f itself), so max_w is a reference-pixel budget from chord_half().
static void draw_fitted(const fig_text_style_t *base, const char *s, const fig_xf_t *f, float cy,
                        fig_color_t c, float a, float max_w)
{
    if (!s[0]) return;
    if (fig_text_width(base, s) <= max_w) { fig_text_mid(base, s, f, FIG_REF_C, cy, c, a); return; }
    char buf[FIG_CRUISE_ROAD_MAX + 4];
    int n = prefix_bytes(base, s, max_w - fig_text_width(base, "…"));
    if (n <= 0) n = utf8_next(s, 0);
    int m = 0;
    for (int i = 0; i < n && s[i] && m < (int)sizeof buf - 4; i++) buf[m++] = s[i];
    buf[m++] = (char)0xE2; buf[m++] = (char)0x80; buf[m++] = (char)0xA6; buf[m] = 0;   // append "…"
    fig_text_mid(base, buf, f, FIG_REF_C, cy, c, a);
}

static void draw_values(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_guidance_t *g = fig_guidance_now();
    const fig_cruise_now_t *n = fig_cruise_now();
    if (!g || !fig_guidance_active()) return;

    char num[8]; const char *unit = "m";
    fmt_dist(g->dist, num, sizeof num, &unit);
    fig_text_mid(&FIG_TYPE_DISPLAY_LARGE, num, f, FIG_REF_C, NAV_NUM_CY, th->onSurface, a);
    fig_text_mid(&FIG_TYPE_LABEL_LARGE, unit, f, FIG_REF_C, NAV_UNIT_CY, th->onSurfaceVariant, a);

    if (n && n->road[0])
        draw_fitted(&FIG_TYPE_CN_BODY_MEDIUM, n->road, f, NAV_ROAD_CY, th->primary, a, chord_half(NAV_ROAD_CY) * 2 * 0.86f);

    if (g->remain_m > 0 || g->remain_s > 0) {
        char trip[64];
        snprintf(trip, sizeof trip, "剩%.1fkm · %d分 · %d灯", g->remain_m / 1000.0, (int)(g->remain_s / 60), g->lights);
        draw_fitted(&FIG_TYPE_CN_BODY_SMALL, trip, f, NAV_TRIP_CY, th->onSurfaceVariant, a, chord_half(NAV_TRIP_CY) * 2 * 0.9f);
    }
}

static void main_draw_moving(const fig_xf_t *f, float a)
{
    if (fig_guidance_active()) draw_values(f, a);
}

static int add_box(int b[][4], int n, int max, float x0, float y0, float x1, float y1)
{
    if (n >= max) return n;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > FIG_REF_W) x1 = FIG_REF_W;
    if (y1 > FIG_REF_H) y1 = FIG_REF_H;
    if (x0 >= x1 || y0 >= y1) return n;
    b[n][0] = (int)x0; b[n][1] = (int)y0; b[n][2] = (int)x1; b[n][3] = (int)y1;
    return n + 1;
}

// Each changing value keeps its own box so the whole cluster is not repainted as one region. The arrow is not here:
// it is still (.draw) and only changes on a new maneuver, which forces a full repaint anyway.
static int main_moving_boxes(int b[][4], int max)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!fig_guidance_active() || !g) return 0;
    const fig_cruise_now_t *n = fig_cruise_now();
    int nb = 0;
    float nw = fig_text_width(&FIG_TYPE_DISPLAY_LARGE, "888"); if (nw < 120) nw = 120;
    nb = add_box(b, nb, max, FIG_REF_C - nw / 2 - 6, 234, FIG_REF_C + nw / 2 + 6, NAV_UNIT_CY + 22);   // number + unit
    if (n && n->road[0])
        nb = add_box(b, nb, max, FIG_REF_C - chord_half(NAV_ROAD_CY), NAV_ROAD_CY - 24, FIG_REF_C + chord_half(NAV_ROAD_CY), NAV_ROAD_CY + 24);
    if (g->remain_m > 0 || g->remain_s > 0)
        nb = add_box(b, nb, max, FIG_REF_C - chord_half(NAV_TRIP_CY), NAV_TRIP_CY - 20, FIG_REF_C + chord_half(NAV_TRIP_CY), NAV_TRIP_CY + 20);
    return nb;
}

// ---------- the screen and the app ----------

static bool main_top_press(void)
{
    fig_nav_back();                                          // leave the HUD; the phone still owns the nav session
    return true;
}

static const fig_screen_t MAIN = {
    .name = "navigate", .app = &NAVIGATE_APP, .time = false,
    .draw = main_draw, .draw_moving = main_draw_moving, .moving_boxes = main_moving_boxes,
    .top_press = main_top_press,
};

static void on_open(void)
{
    fig_nav_open_from(0, 0, 0);                              // no icon-grow animation: the HUD appears in place
    fig_nav_jump(&MAIN);
}

const fig_app_t NAVIGATE_APP = {
    .id = "navigate", .name = "导航", .icon = FIG_ICON_LOCATION, .icon_image = &NAVIGATE_ICON,
    .seed = 0x2F6BD9,
    .on_open = on_open,
};
