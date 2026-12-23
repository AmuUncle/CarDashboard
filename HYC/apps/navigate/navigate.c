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
#define NAV_NUM_CY   250.0f        // the big distance number
#define NAV_UNIT_CY  298.0f        // its unit (km / m)
#define NAV_ROAD_CY  344.0f        // the next road name
#define NAV_TRIP_CY  396.0f        // the whole-route trip line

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

// The maneuver direction codes (iOS NaviBridge.iconToDir). A canonical arrow points straight up (0°); the turn angle
// rotates it clockwise (left is negative), matching fig_gfx's screen-space convention (y grows down).
static float dir_angle(const char *d)
{
    if (!strcmp(d, "R")) return 90.0f;
    if (!strcmp(d, "SR")) return 45.0f;
    if (!strcmp(d, "L")) return -90.0f;
    if (!strcmp(d, "SL")) return -45.0f;
    if (!strcmp(d, "U")) return 180.0f;
    return 0.0f;                                            // "S", "A" and anything else: straight ahead
}

// ---------- the still part: background, arrow, placeholder ----------

static void draw_arrow(const fig_xf_t *f, float a, const fig_guidance_t *g)
{
    const fig_theme_t *th = fig_theme();
    float k = f->k;
    float cx = NAV_ARROW_CX, cy = NAV_ARROW_CY;

    // Arrive: a destination mark (a ring with a dot) instead of a turning arrow.
    if (!strcmp(g->dir, "A")) {
        fig_circle(f, cx, cy, 48, th->primary, a);
        fig_circle(f, cx, cy, 34, fig_color_dim(th->onSurface, 0.05f), a);   // punch the ring, matching the backdrop
        fig_circle(f, cx, cy, 15, th->primary, a);
        return;
    }

    // One canonical up-arrow, rotated about (cx, cy) by the turn angle, then mapped through f.
    float deg = isnan(g->angle) ? dir_angle(g->dir) : g->angle;
    float rad = deg * FIG_PI / 180.0f, cs = cosf(rad), sn = sinf(rad);
#define ROX(px, py) (cx + ((px) - cx) * cs - ((py) - cy) * sn)
#define ROY(px, py) (cy + ((px) - cx) * sn + ((py) - cy) * cs)
    float tipx = ROX(cx, cy - 60), tipy = ROY(cx, cy - 60);           // the point
    float hlx = ROX(cx - 30, cy - 14), hly = ROY(cx - 30, cy - 14);   // head's left base
    float hrx = ROX(cx + 30, cy - 14), hry = ROY(cx + 30, cy - 14);   // head's right base
    float shx = ROX(cx, cy - 14), shy = ROY(cx, cy - 14);             // the shaft's top (the head's middle)
    float sbx = ROX(cx, cy + 58), sby = ROY(cx, cy + 58);             // the shaft's bottom
    fig_gfx_line(FIG_X(f, shx), FIG_Y(f, shy), FIG_X(f, sbx), FIG_Y(f, sby), 17 * k, th->primary, a);   // figos-lint: allow (through FIG_X/FIG_Y and f->k)
    float head[6] = { FIG_X(f, tipx), FIG_Y(f, tipy), FIG_X(f, hlx), FIG_Y(f, hly), FIG_X(f, hrx), FIG_Y(f, hry) };
    fig_gfx_fill_poly(head, 3, th->primary, a);                        // figos-lint: allow (through FIG_X/FIG_Y)
#undef ROX
#undef ROY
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
    nb = add_box(b, nb, max, FIG_REF_C - nw / 2 - 6, 214, FIG_REF_C + nw / 2 + 6, NAV_UNIT_CY + 22);   // number + unit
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
