// Navigate (PLAN-025 阶段B): a 1:1 port of MotoNav's big-arrow page — the nav view shown when no map is on screen
// (NavigationPage.drawNavFrame). The phone is the engine; everything is read from two RAM snapshots: fig_guidance
// (maneuver + angle, lanes, hint banners, trip progress) and fig_cruise (the shared speed, camera and road name the
// same #v/#k/#CN frames fill). Layout, glyph geometry and ring sizes follow the reference firmware's constants; its
// 466 × 466 space is figOS's reference space, so the numbers carry straight over. Colours come only from theme roles
// (AGENTS.md rule 1), which fixes the exact hexes but keeps the meaning: white ink → onSurface, the near-stage orange
// and the far grey → warning / a dimmed onSurface, camera red → error, trip green → success, the ring track → track.
//
// The still part (.draw) is the rings, the maneuver glyph, the lanes, the banners and the GPS mark — they change only
// when a frame arrives or a state flips. The once-a-second values (speed block, distance, road, trip line) live in
// .draw_moving with their own boxes. Ring/tick animation is advanced in .step (the OS calls it once a frame before
// the draw passes) reading fig_now() and fig_guidance_version(), so it never blocks and both draw passes hash the
// same numbers (fig_gfx.h: an unchanged frame is not drawn or sent). No map, no PSRAM, no allocation, no task.
#include "navigate.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ----- the arrow page's layout (MotoNav DeviceContext.h, 466 reference px) -----
#define NAV_CX           233.0f    // the reference centre (= FIG_REF_C), named as the firmware does
#define NAV_RING_R       222.0f    // the edge ring's radius (ring centre line)
#define NAV_RING_W       10.0f     // the countdown track/progress thickness (MotoNav RING_R ± 5)
#define NAV_RING_W_NEAR  14.0f     // the near-stage progress is a touch thicker
#define NAV_TRIP_H       2.0f      // the trip ring's half width (a thin 4 px ring)
#define NAV_OVER_R       230.5f    // the overspeed band (228…233)
#define NAV_OVER_W       5.0f
#define NAV_RED_R        227.0f    // the data-interrupted red ring (222…232)
#define NAV_RED_W        10.0f
#define NAV_SPEED_Y      50.0f     // the speed number's top
#define NAV_ICON_CY      188.0f    // glyph centre, no lanes (the fit recentres it in the region anyway)
#define NAV_ICON_CY_LANE 172.0f    // glyph centre, with lanes
#define NAV_ICON_TOP     120.0f    // the glyph region's top (below "km/h")
#define NAV_ICON_MAX_W   250.0f    // the glyph's max width
#define NAV_LANES_Y      238.0f    // the lane row's top
#define NAV_LANES_H      32.0f
#define NAV_LANES_MAXW   300.0f
#define NAV_DIST_Y       270.0f    // distance's top, no lanes
#define NAV_DIST_Y_LANE  278.0f    // distance's top, with lanes
#define NAV_ROAD_Y       334.0f    // road name's top
#define NAV_BOTTOM_Y     372.0f    // trip line's top
#define NAV_BANNER_Y     128.0f    // hint banner's text top
#define NAV_TEXT_R       200.0f    // text stays inside this radius
#define NAV_SIGN_X       298.0f    // the camera sign's centre
#define NAV_SIGN_Y       76.0f
#define NAV_FAR_M        500       // beyond this the turn shows as a far preview
#define NAV_NEAR_M       100       // inside this the arrow and the countdown go orange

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

static float clampf_(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/// MotoNav's distText: "1.2km" or "850m".
static void dist_text(int m, char *out, size_t n)
{
    if (m < 0) m = 0;
    if (m >= 1000) snprintf(out, n, "%.1fkm", m / 1000.0);
    else snprintf(out, n, "%dm", m);
}

// ---------- the central glyph, recorded then fit (MotoNav iconBegin/iconFitAt/iconEnd) ----------
// A thick line has a flat start and a round tip (MotoNav thickLine); the arrowhead is a triangle; the arrive mark and
// preview rings are discs. Every primitive is recorded in the reference space around (NAV_CX, cy), then the whole
// recording is shrunk-and-centred into [top, bottom] × maxW (shrink only, never enlarge) and flushed through f.

enum { P_LINE = 0, P_FILL, P_DISC };
typedef struct {
    float pt[36];        // up to 18 points, pre-fit reference coords
    int n;               // points used
    float w;             // stroke width (P_LINE/P_FILL) or disc radius (P_DISC), pre-fit
    fig_color_t c;
    float alpha;
    uint8_t kind;
} nav_prim_t;

#define NAV_PRIM_MAX 40
static nav_prim_t s_pr[NAV_PRIM_MAX];
static int s_pn;
static float s_bx0, s_by0, s_bx1, s_by1;      // the recording's bbox (post half-width)

static void p_track(float x, float y, float pad)
{
    if (x - pad < s_bx0) s_bx0 = x - pad;
    if (x + pad > s_bx1) s_bx1 = x + pad;
    if (y - pad < s_by0) s_by0 = y - pad;
    if (y + pad > s_by1) s_by1 = y + pad;
}

static void p_begin(void)
{
    s_pn = 0;
    s_bx0 = s_by0 = 1e9f; s_bx1 = s_by1 = -1e9f;
}

static void p_path(const float *xy, int n, float w, fig_color_t c, float alpha)   // a stroked polyline, round joins
{
    if (s_pn >= NAV_PRIM_MAX || n < 2 || n > 18) return;
    nav_prim_t *p = &s_pr[s_pn++];
    p->kind = P_LINE; p->n = n; p->w = w; p->c = c; p->alpha = alpha;
    memcpy(p->pt, xy, sizeof(float) * 2 * (size_t)n);
    for (int i = 0; i < n; i++) p_track(p->pt[2 * i], p->pt[2 * i + 1], w / 2.0f);
}

static void p_line(float x0, float y0, float x1, float y1, float w, fig_color_t c, float alpha)
{
    float xy[4] = { x0, y0, x1, y1 };
    p_path(xy, 2, w, c, alpha);
}

static void p_tri(float ax, float ay, float bx, float by, float cx, float cy, fig_color_t c, float alpha)
{
    if (s_pn >= NAV_PRIM_MAX) return;
    nav_prim_t *p = &s_pr[s_pn++];
    p->kind = P_FILL; p->n = 3; p->w = 0; p->c = c; p->alpha = alpha;
    p->pt[0] = ax; p->pt[1] = ay; p->pt[2] = bx; p->pt[3] = by; p->pt[4] = cx; p->pt[5] = cy;
    p_track(ax, ay, 0); p_track(bx, by, 0); p_track(cx, cy, 0);
}

static void p_disc(float cx, float cy, float r, fig_color_t c, float alpha)
{
    if (s_pn >= NAV_PRIM_MAX) return;
    nav_prim_t *p = &s_pr[s_pn++];
    p->kind = P_DISC; p->n = 1; p->w = r; p->c = c; p->alpha = alpha;
    p->pt[0] = cx; p->pt[1] = cy;
    p_track(cx, cy, r);
}

/// MotoNav arrowHead: deg 0 = up, -90 = left, 90 = right, 180 = down; s = head length.
static void p_head(float x, float y, float deg, float s, fig_color_t c, float alpha)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar), px = cosf(ar), py = sinf(ar);
    p_tri(x + dx * s, y + dy * s, x + px * s * 0.8f, y + py * s * 0.8f, x - px * s * 0.8f, y - py * s * 0.8f, c, alpha);
}

/// Fit the recording into a region (shrink only) and blit it through f.
static void p_flush(const fig_xf_t *f, float a, float top, float bottom, float maxW)
{
    if (!s_pn || s_bx1 <= s_bx0 || s_by1 <= s_by0) return;
    float w = s_bx1 - s_bx0, h = s_by1 - s_by0;
    float sc = fminf(1.0f, fminf((bottom - top) / h, maxW / w));
    float ox = NAV_CX - (s_bx0 + s_bx1) / 2.0f * sc;
    float oy = (top + bottom) / 2.0f - (s_by0 + s_by1) / 2.0f * sc;
    for (int i = 0; i < s_pn; i++) {
        const nav_prim_t *p = &s_pr[i];
        float aa = a * p->alpha;
        if (aa <= 0.004f) continue;
        if (p->kind == P_DISC) {
            fig_circle(f, ox + p->pt[0] * sc, oy + p->pt[1] * sc, p->w * sc, p->c, aa);
            continue;
        }
        float q[36];
        for (int j = 0; j < p->n; j++) {
            q[2 * j] = FIG_X(f, ox + p->pt[2 * j] * sc);            // figos-lint: allow (through FIG_X/FIG_Y and f->k)
            q[2 * j + 1] = FIG_Y(f, oy + p->pt[2 * j + 1] * sc);    // figos-lint: allow (through FIG_X/FIG_Y and f->k)
        }
        if (p->kind == P_FILL) fig_gfx_fill_poly(q, p->n, p->c, aa);                         // figos-lint: allow (through FIG_X/FIG_Y)
        else fig_gfx_polyline(q, p->n, p->w * sc * f->k, p->c, aa);                          // figos-lint: allow (through FIG_X/FIG_Y and f->k)
    }
    s_pn = 0;
}

// ---------- the vector glyphs (MotoNav VectorDrawing.h) ----------

/// bentStroke: a vertical stem that rounds a fillet into an arm of length `arm` turned `deg` (0 = up).
/// Returns the arm's end in (ex, ey). stemC/armC may differ (the far preview: white stem, grey arm).
static void v_bent(float ox, float oy, float stem, float arm, float deg, float fillet, float w,
                   fig_color_t stemC, fig_color_t armC, float maxT, float alpha, float *ex, float *ey)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar);
    float t = fillet * tanf(fabsf(ar) / 2.0f);
    if (fabsf(deg) > 3.0f) {
        float minT = fminf(fillet * 0.55f, maxT);      // v1.8.1: even a shallow bend shows an arc, not a corner
        if (t < minT) t = minT;
    }
    t = fminf(t, maxT); t = fminf(t, arm * 0.7f); t = fminf(t, stem * 0.7f);
    float p1x = ox, p1y = oy + t, p2x = ox + dx * t, p2y = oy + dy * t;
    *ex = ox + dx * arm; *ey = oy + dy * arm;
    if (t < 0.5f && fabsf(deg) < 1.0f && stemC.r == armC.r && stemC.g == armC.g && stemC.b == armC.b) {
        p_line(ox, oy + stem, *ex, *ey, w, stemC, alpha);          // straight on: one piece, no seam
        return;
    }
    float xy[36];
    int n = 0;
    xy[n++] = p1x; xy[n++] = p1y;
    for (int i = 1; i <= 12; i++) {                                 // the fillet: a quadratic from p1 to p2
        float u = (float)i / 12.0f, v = 1.0f - u;
        xy[n++] = v * v * p1x + 2.0f * v * u * ox + u * u * p2x;
        xy[n++] = v * v * p1y + 2.0f * v * u * oy + u * u * p2y;
    }
    xy[n++] = *ex; xy[n++] = *ey;
    p_path(xy, n / 2, w, armC, alpha);
    p_line(ox, oy + stem, p1x, p1y, w, stemC, alpha);
}

/// drawTurn: the mid/near-stage arrow turned by the junction angle (k = the glyph's scale).
static void v_turn(float deg, fig_color_t c, float cy, float k, float alpha)
{
    float sv = clampf_((fabsf(deg) - 90.0f) / 60.0f, 0.0f, 1.0f);   // a sharp bend lengthens and thins
    float W = (42.0f - 6.0f * sv) * k, STEM = (86.0f + 40.0f * sv) * k, ARM = (78.0f + 30.0f * sv) * k,
         HEAD = (62.0f - 6.0f * sv) * k;
    // the arrow sits centred on (NAV_CX, cy) before the fit; MotoNav centres the whole bbox there first.
    float ox = NAV_CX, oy = cy;
    float hx, hy;
    v_bent(ox, oy, STEM, ARM, deg, 40.0f * k, W, c, c, (40.0f - 28.0f * sv) * k, alpha, &hx, &hy);
    p_head(hx, hy, deg, HEAD, c, alpha);
}

/// drawUturn: up the right leg, over the top (a 16-segment arc), down the left, head pointing down.
static void v_uturn(fig_color_t c, float cy, float k, float alpha)
{
    float W = 42.0f * k, R = 54.0f * k, LEG = 130.0f * k, DOWN = 44.0f * k, HEAD = 50.0f * k;
    float ox = NAV_CX, oy = cy;
    p_line(ox + R, oy + LEG, ox + R, oy, W, c, alpha);
    float xy[36];
    int n = 0;
    xy[n++] = ox + R; xy[n++] = oy;
    for (int i = 1; i <= 16; i++) {
        float t = FIG_PI * (float)i / 16.0f;
        xy[n++] = ox + R * cosf(t); xy[n++] = oy - R * sinf(t);
    }
    p_path(xy, 17, W, c, alpha);
    p_line(ox - R, oy, ox - R, oy + DOWN, W, c, alpha);
    p_head(ox - R, oy + DOWN, 180.0f, HEAD, c, alpha);
}

/// drawArrive: the destination target (MotoNav paints it green when the page's ink is white).
static void v_arrive(fig_color_t c, float cy, float k, float alpha)
{
    p_disc(NAV_CX, cy, 88.0f * k, c, alpha);
    p_disc(NAV_CX, cy, 43.0f * k, fig_color_dim(c, 0.0f), alpha);   // the black punch-out (the page's ground)
    p_disc(NAV_CX, cy, 20.0f * k, c, alpha);
}

/// dirAngle: the phone's junction angle when it agrees with the direction code, else the code's own angle.
static bool dir_angle(const fig_guidance_t *g, float *deg)
{
    const char *d = g->dir;
    bool left = !strcmp(d, "L") || !strcmp(d, "SL");
    bool right = !strcmp(d, "R") || !strcmp(d, "SR");
    if (!isnan(g->angle) && (left || right)) {
        if ((left && g->angle < 0) || (right && g->angle > 0)) { *deg = clampf_((float)g->angle, -150.0f, 150.0f); return true; }
    }
    if (!strcmp(d, "L"))  { *deg = -90.0f; return true; }
    if (!strcmp(d, "R"))  { *deg = 90.0f;  return true; }
    if (!strcmp(d, "SL")) { *deg = -45.0f; return true; }
    if (!strcmp(d, "SR")) { *deg = 45.0f;  return true; }
    return false;
}

/// drawBigIcon: the mid/near-stage glyph for a direction code, fit into [top, bottom].
static void draw_big_icon(const fig_xf_t *f, float a, const fig_guidance_t *g, fig_color_t c,
                          float cy, float laneK, float top, float bottom)
{
    const fig_theme_t *th = fig_theme();
    float deg;
    p_begin();
    if (!strcmp(g->dir, "U")) v_uturn(c, cy, 0.70f * laneK, a);
    else if (!strcmp(g->dir, "A")) v_arrive(c.r > 0.9f && c.g > 0.9f && c.b > 0.9f ? th->success : c, cy, 0.78f * laneK, a);
    else if (dir_angle(g, &deg)) v_turn(deg, c, cy, 0.78f * laneK, a);
    else v_turn(0.0f, c, cy, 0.62f * laneK, a);            // straight on
    p_flush(f, a, top, bottom, NAV_ICON_MAX_W);
}

/// drawPreview: the far-stage hint — a white straight shaft with a grey turn, u-turn or target riding above it.
static void draw_preview(const fig_xf_t *f, float a, const fig_guidance_t *g,
                         fig_color_t white, fig_color_t dim, float cy, float k, float top, float bottom)
{
    const char *dir = g->dir;
    float deg;
    p_begin();
    if (!strcmp(dir, "U")) {                                    // drawPreviewUturn
        float W = 30.0f * k, STEM = 175.0f * k, R = 30.0f * k, DOWN = 26.0f * k, HEAD = 42.0f * k;
        float ox = NAV_CX, oy = cy;
        float xy[36]; int n = 0; xy[n++] = ox; xy[n++] = oy;
        for (int i = 1; i <= 12; i++) {
            float t = FIG_PI * (float)i / 12.0f;
            xy[n++] = ox - R + R * cosf(t); xy[n++] = oy - R * sinf(t);
        }
        p_path(xy, 13, W, dim, a);
        p_line(ox - 2 * R, oy, ox - 2 * R, oy + DOWN, W, dim, a);
        p_head(ox - 2 * R, oy + DOWN, 180.0f, HEAD * 0.8f, dim, a);
        p_line(ox, oy + STEM, ox, oy, W, white, a);
    } else if (!strcmp(dir, "A")) {                             // drawPreviewArrive
        float W = 30.0f * k, STEM = 175.0f * k, TR = 32.0f * k;
        float oy = cy, ty = oy - TR - 8.0f * k;
        p_line(NAV_CX, oy + STEM, NAV_CX, oy, W, white, a);
        p_disc(NAV_CX, ty, TR, dim, a);
        p_disc(NAV_CX, ty, TR / 2.0f, fig_color_dim(white, 0.0f), a);
        p_disc(NAV_CX, ty, TR / 5.0f, dim, a);
    } else if (dir_angle(g, &deg)) {                            // drawPreviewTurn
        float sv = clampf_((fabsf(deg) - 90.0f) / 60.0f, 0.0f, 1.0f);
        float W = 30.0f * k, STEM = 175.0f * k, ARM = (52.0f + 25.0f * sv) * k, HEAD = 42.0f * k;
        float ox = NAV_CX, oy = cy;
        float hx, hy;
        v_bent(ox, oy, STEM, ARM, deg, 26.0f * k, W, white, dim, (26.0f - 16.0f * sv) * k, a, &hx, &hy);
        p_head(hx, hy, deg, HEAD, dim, a);
    } else {                                                    // far straight: the white shaft alone
        float W = 30.0f * k, STEM = 175.0f * k;
        p_line(NAV_CX, cy + STEM / 2.0f, NAV_CX, cy - STEM / 2.0f, W, white, a);
    }
    p_flush(f, a, top, bottom, NAV_ICON_MAX_W);
}

// ---------- the lanes (MotoNav LaneDrawing.h) ----------

/// Amap lane direction code → direction bits (1 straight, 2 left, 4 right, 8 left-u, 16 right-u).
static uint8_t lane_flags(uint8_t code)
{
    switch (code) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 1 | 2;
        case 3: return 4;
        case 4: return 1 | 4;
        case 5: return 8;
        case 6: return 2 | 4;
        case 7: return 1 | 2 | 4;
        case 8: return 16;
        case 9: return 1 | 8;
        case 10: return 1 | 16;
        case 11: return 2 | 8;
        case 12: return 4 | 16;
        default: return 1;
    }
}

static void lane_arc(const fig_xf_t *f, float a, float ox, float oy, float r, float a0, float a1, float w, fig_color_t c)
{
    float xy[10]; int n = 0;                       // 4 segments (5 points), angles in degrees (0 right, 90 down)
    for (int i = 0; i <= 4; i++) {
        float ang = (a0 + (a1 - a0) * (float)i / 4.0f) * (FIG_PI / 180.0f);
        xy[n++] = FIG_X(f, ox + r * cosf(ang)); xy[n++] = FIG_Y(f, oy + r * sinf(ang));   // figos-lint: allow (through FIG_X/FIG_Y)
    }
    fig_gfx_polyline(xy, 5, w * f->k, c, a);        // figos-lint: allow (through FIG_X/FIG_Y and f->k)
}

static void lane_head(const fig_xf_t *f, float a, float x, float y, float deg, float s, fig_color_t c)
{
    float ar = deg * (FIG_PI / 180.0f);
    float dx = sinf(ar), dy = -cosf(ar), px = cosf(ar), py = sinf(ar);
    float tri[6] = {
        FIG_X(f, x + dx * s),      FIG_Y(f, y + dy * s),
        FIG_X(f, x + px * s * 0.8f), FIG_Y(f, y + py * s * 0.8f),   // figos-lint: allow (through FIG_X/FIG_Y)
        FIG_X(f, x - px * s * 0.8f), FIG_Y(f, y - py * s * 0.8f),   // figos-lint: allow (through FIG_X/FIG_Y)
    };
    fig_gfx_fill_poly(tri, 3, c, a);                // figos-lint: allow (through FIG_X/FIG_Y)
}

/// drawLaneGlyph: the direction symbol inside one lane slot (k = h/32).
static void lane_glyph(const fig_xf_t *f, float a, float cx, float y0, float h, uint8_t flags, fig_color_t col)
{
    float k = h / 32.0f, w = 4.6f * k, hs = 6.8f * k;
    float base = y0 + h, top = y0 + 3.0f * k;
#define LX(v) FIG_X(f, v)
#define LY(v) FIG_Y(f, v)
    if (flags & 1) {                                            // straight
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(top + hs), w * f->k, col, a);          // figos-lint: allow (through FIG_X/FIG_Y and f->k)
        lane_head(f, a, cx, top + hs, 0.0f, hs, col);
    }
    if (flags & (2 | 4)) {                                      // left/right: stem → fillet → arm → head
        float rr = 4.5f * k, arm = 9.0f * k;
        float cy = y0 + h * ((flags & 1) ? 0.6f : 0.42f);
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(cy + rr), w * f->k, col, a);            // figos-lint: allow (through FIG_X/FIG_Y and f->k)
        if (flags & 4) {
            lane_arc(f, a, cx + rr, cy + rr, rr, 180.0f, 270.0f, w, col);
            fig_gfx_line(LX(cx + rr), LY(cy), LX(cx + arm), LY(cy), w * f->k, col, a);    // figos-lint: allow (through FIG_X/FIG_Y and f->k)
            lane_head(f, a, cx + arm, cy, 90.0f, hs, col);
        }
        if (flags & 2) {
            lane_arc(f, a, cx - rr, cy + rr, rr, 0.0f, -90.0f, w, col);
            fig_gfx_line(LX(cx - rr), LY(cy), LX(cx - arm), LY(cy), w * f->k, col, a);    // figos-lint: allow (through FIG_X/FIG_Y and f->k)
            lane_head(f, a, cx - arm, cy, -90.0f, hs, col);
        }
    }
    if (flags & (8 | 16)) {                                     // u-turn: stem → half arc → down → head
        float u = 4.2f * k, ut = top + 6.0f * k + u, down = y0 + h * 0.62f;
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(ut), w * f->k, col, a);                 // figos-lint: allow (through FIG_X/FIG_Y and f->k)
        if (flags & 8) {
            lane_arc(f, a, cx - u, ut, u, 0.0f, -180.0f, w, col);
            fig_gfx_line(LX(cx - 2 * u), LY(ut), LX(cx - 2 * u), LY(down - hs), w * f->k, col, a);   // figos-lint: allow (through FIG_X/FIG_Y and f->k)
            lane_head(f, a, cx - 2 * u, down - hs, 180.0f, hs, col);
        }
        if (flags & 16) {
            lane_arc(f, a, cx + u, ut, u, 180.0f, 360.0f, w, col);
            fig_gfx_line(LX(cx + 2 * u), LY(ut), LX(cx + 2 * u), LY(down - hs), w * f->k, col, a);   // figos-lint: allow (through FIG_X/FIG_Y and f->k)
            lane_head(f, a, cx + 2 * u, down - hs, 180.0f, hs, col);
        }
    }
    if (!(flags & (1 | 2 | 4 | 8 | 16))) {                      // no direction bits: draw straight
        fig_gfx_line(LX(cx), LY(base), LX(cx), LY(top + hs), w * f->k, col, a);           // figos-lint: allow (through FIG_X/FIG_Y and f->k)
        lane_head(f, a, cx, top + hs, 0.0f, hs, col);
    }
#undef LX
#undef LY
}

/// drawLanes: the recommended (white) glyph over the drivable (grey) one, per lane, with dashed separators.
static void draw_lanes(const fig_xf_t *f, float a, const fig_guidance_t *g, fig_color_t dim, fig_color_t sep,
                       fig_color_t white, float y0)
{
    int n = g->lane_n;
    if (n <= 0) return;
    float lw = fminf(36.0f * NAV_LANES_H / 32.0f, NAV_LANES_MAXW / n);
    float x0 = NAV_CX - lw * n / 2.0f;
    for (int i = 0; i < n; i++) {
        float cx = x0 + lw * (i + 0.5f);
        bool rec = g->lane_fr[i] != 0xF;
        lane_glyph(f, a, cx, y0, NAV_LANES_H, lane_flags(g->lane_bg[i]), rec ? sep : dim);
        if (rec) lane_glyph(f, a, cx, y0, NAV_LANES_H, lane_flags(g->lane_fr[i]), white);
    }
    for (int i = 1; i < n; i++)                                  // the dashed separators between lanes
        for (float y = y0; y < y0 + NAV_LANES_H; y += 8.0f)
            fig_gfx_line(FIG_X(f, x0 + lw * i), FIG_Y(f, y), FIG_X(f, x0 + lw * i), FIG_Y(f, y + 4.0f),   // figos-lint: allow (through FIG_X/FIG_Y)
                         f->k, sep, a);
}

// ---------- the edge rings (MotoNav ProgressRings.h) ----------

// fig_gfx_arc: 0 = 3 o'clock, clockwise on screen; MotoNav measures from the top. So a fraction p maps to
// a0 = -π/2, a1 = -π/2 + p·2π. Round caps give the reference firmware's end discs.
static void ring_arc(const fig_xf_t *f, float a, float frac, float r, float w, fig_color_t c)
{
    float a0 = -FIG_PI / 2.0f, a1 = a0 + frac * 2.0f * FIG_PI;
    fig_gfx_arc(FIG_X(f, NAV_CX), FIG_Y(f, NAV_CX), r * f->k, w * f->k, a0, a1, c, a);   // figos-lint: allow (through FIG_X/FIG_Y and f->k)
}

static void ring_full(const fig_xf_t *f, float a, float r, float w, fig_color_t c)
{
    fig_gfx_arc(FIG_X(f, NAV_CX), FIG_Y(f, NAV_CX), r * f->k, w * f->k, 0.0f, 2.0f * FIG_PI, c, a);   // figos-lint: allow (through FIG_X/FIG_Y and f->k)
}

/// drawTripRing: whole route as the outer ring — a green track, the driven part grey, a position dot.
static void draw_trip_ring(const fig_xf_t *f, float a, float p, fig_color_t green, fig_color_t grey,
                           fig_color_t dotInk, fig_color_t dotWhite)
{
    ring_full(f, a, NAV_RING_R, NAV_TRIP_H * 2.0f, green);
    if (p > 0.002f) ring_arc(f, a, p, NAV_RING_R, NAV_TRIP_H * 2.0f, grey);
    if (p > 0.002f && p < 0.998f) {
        float ang = p * 2.0f * FIG_PI;
        float x = NAV_CX + NAV_RING_R * sinf(ang), y = NAV_CX - NAV_RING_R * cosf(ang);
        fig_circle(f, x, y, 5.0f, dotInk, a);
        fig_circle(f, x, y, 3.5f, dotWhite, a);
    }
}

// ---------- the speed block, the camera sign, the banners ----------

static void draw_speed_block(const fig_xf_t *f, float a, const fig_cruise_now_t *n, bool over, fig_color_t white,
                             fig_color_t red, fig_color_t grey, fig_color_t signRed)
{
    if (!n || n->speed < 0) return;
    float sx = n->has_cam ? 200.0f : NAV_CX;
    char buf[16];
    snprintf(buf, sizeof buf, "%d", (int)n->speed);
    // MotoNav PLAN-039: the seven-segment speed digit at scale 0.5 (≈ 40 px tall) so it clears the glyph region.
    fig_text_style_t spd = fig_text_scaled(&FIG_TYPE_SPD80, 0.5f);
    fig_text_mid(&spd, buf, f, sx, NAV_SPEED_Y + fig_text_cap_height(&spd) / 2.0f, over ? red : white, a);
    fig_text_style_t kmh = fig_text_scaled(&FIG_TYPE_LABEL_LARGE, 0.5f);
    fig_text_mid(&kmh, "km/h", f, sx, NAV_SPEED_Y + 46.0f + fig_text_cap_height(&kmh) / 2.0f,
                 over ? red : grey, a);
    if (n->has_cam) {
        fig_circle(f, NAV_SIGN_X, NAV_SIGN_Y, 28.0f, signRed, a);            // the sign's red ring
        fig_circle(f, NAV_SIGN_X, NAV_SIGN_Y, 21.0f, white, a);             // its white face
        char lim[8];
        snprintf(lim, sizeof lim, "%d", (int)n->cam_limit);
        float lk = strlen(lim) >= 3 ? 0.4f : 0.62f;
        fig_text_style_t ls = fig_text_scaled(&FIG_TYPE_NUMERAL_LARGE, lk);
        fig_text_mid(&ls, lim, f, NAV_SIGN_X, NAV_SIGN_Y, fig_color_dim(white, 0.0f), a);   // the limit, in black
        char cd[16];
        dist_text(n->cam_dist, cd, sizeof cd);
        fig_text_style_t cs = fig_text_scaled(&FIG_TYPE_LABEL_MEDIUM, 0.5f);
        fig_text_mid(&cs, cd, f, NAV_SIGN_X, NAV_SIGN_Y + 34.0f + fig_text_cap_height(&cs) / 2.0f, over ? red : grey, a);
    }
}

/// drawBanner: a dimmed capsule behind centred text (MotoNav drawBanner's dimRect + printCentered).
static void draw_banner(const fig_xf_t *f, float a, const char *s, float y, fig_color_t col)
{
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_LABEL_LARGE, 0.6f);
    float tw = fig_text_width(&st, s), w = tw + 24.0f;
    fig_rrect(f, NAV_CX - w / 2.0f, y - 6.0f, w, 28.0f, FIG_RADIUS_FULL(28.0f), fig_color_dim(col, 0.14f), a * 0.9f);   // figos-lint: allow (a stadium capsule through FIG_RADIUS_FULL)
    fig_text_mid(&st, s, f, NAV_CX, y + fig_text_cap_height(&st) / 2.0f, col, a);
}

/// drawNavHints: REROUTING… (≤ 20 s) or FASTER ROUTE -Xmin (≤ 30 s); the weak-GPS mark top-left.
static void draw_hints(const fig_xf_t *f, float a, const fig_guidance_t *g, float y,
                       fig_color_t orange, fig_color_t green, fig_color_t red, fig_color_t ink, fig_color_t white)
{
    double now = fig_now();
    bool reroute = g->rerouting && g->reroute_at > 0 && now - g->reroute_at <= 20.0;
    bool faster = g->faster_at > 0 && now - g->faster_at <= 30.0;
    if (reroute) {
        int dots = 1 + (int)(now / 0.4) % 3;                 // the animated ellipsis MotoNav cycles
        char b[32];
        snprintf(b, sizeof b, "REROUTING%.*s", dots, "...");
        draw_banner(f, a, b, y, orange);
    } else if (faster) {
        char b[40];
        snprintf(b, sizeof b, "FASTER ROUTE  -%dmin", g->faster_min);
        draw_banner(f, a, b, y, green);
    }
    if (g->gps_weak) {
        float gx = NAV_CX - 128.0f, gy = 150.0f;
        fig_circle(f, gx, gy, 19.0f, ink, a);
        fig_circle(f, gx, gy, 17.0f, fig_color_dim(ink, 0.35f), a);
        fig_text_style_t st = fig_text_scaled(&FIG_TYPE_LABEL_LARGE, 0.42f);
        fig_text_mid(&st, "GPS", f, gx, gy + fig_text_cap_height(&st) / 2.0f, orange, a);
        fig_gfx_line(FIG_X(f, gx - 11.0f), FIG_Y(f, gy + 9.0f), FIG_X(f, gx + 11.0f), FIG_Y(f, gy - 9.0f),   // figos-lint: allow (through FIG_X/FIG_Y)
                     2.0f * f->k, red, a);                                        // figos-lint: allow (through f->k)
        fig_gfx_line(FIG_X(f, gx - 11.0f), FIG_Y(f, gy + 10.0f), FIG_X(f, gx + 11.0f), FIG_Y(f, gy - 8.0f),   // figos-lint: allow (through FIG_X/FIG_Y)
                     2.0f * f->k, red, a);                                        // figos-lint: allow (through f->k)
        (void)white;
    }
}

// ---------- the still part: rings, glyph, lanes, banners ----------

// The ring/tick values .draw reads, advanced once a frame in .step (declared here so draw_still can read them;
// nav_anim_update below owns them).
static uint32_t s_anim_ver;                 // last fig_guidance_version() we integrated
static double  s_last_packet;               // fig_now() of that packet (for the cadence)
static float   s_cadence = 1.0f;            // seconds per packet, clamped 0.2…2 (MotoNav TurnRingMotion)
static double  s_ring_start; static float s_ring_from, s_ring_to, s_ring_dur;
static double  s_trip_start; static float s_trip_from, s_trip_to, s_trip_dur;
static float   s_ring_shown, s_trip_shown = -1.0f;   // what .draw reads (trip: -1 = no ring)
static char    s_ring_dir[4];
static bool    s_ring_active;
static bool    s_text_held;              // our screen grew the text rasteriser and is still on the stack

static void draw_still(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_guidance_t *g = fig_guidance_now();
    fig_color_t white = th->onSurface;
    fig_color_t ink = fig_color_dim(white, 0.0f);
    fig_color_t orange = th->warning;
    fig_color_t yellow = th->warning;
    fig_color_t red = th->error;
    fig_color_t green = th->success;
    fig_color_t grey = fig_color_dim(white, 0.42f);
    fig_color_t sep = fig_color_dim(white, 0.20f);
    fig_color_t signRed = th->error;

    bool isS = !strcmp(g->dir, "S");
    bool far = !isS && g->dist > NAV_FAR_M;
    bool near = !isS && g->dist <= NAV_NEAR_M;
    bool lanes = g->lane_n > 0;
    const fig_cruise_now_t *n = fig_cruise_now();
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;
    float laneK = lanes ? 0.85f : 1.0f;
    float iconCy = lanes ? NAV_ICON_CY_LANE : NAV_ICON_CY;

    // the edge: the countdown ring (with its track) or the trip ring; plus the overspeed band
    if (s_ring_active) {
        ring_full(f, a, NAV_RING_R, NAV_RING_W, th->track);
        ring_arc(f, a, s_ring_shown, NAV_RING_R, near ? NAV_RING_W_NEAR : NAV_RING_W, near ? orange : yellow);
    } else if (s_trip_shown >= 0) {
        draw_trip_ring(f, a, s_trip_shown, green, th->outline, ink, white);
    } else if (!isS) {
        ring_full(f, a, NAV_RING_R, NAV_RING_W, th->track);
    }
    if (over) ring_full(f, a, NAV_OVER_R, NAV_OVER_W, red);

    // the central glyph
    float iconTop = NAV_ICON_TOP, iconBot = (lanes ? NAV_LANES_Y : NAV_DIST_Y) - 8.0f;
    if (far) draw_preview(f, a, g, white, grey, iconCy, 0.66f * laneK, iconTop, iconBot);
    else if (isS) draw_big_icon(f, a, g, white, iconCy, laneK, iconTop, iconBot);
    else draw_big_icon(f, a, g, near ? orange : white, iconCy, laneK, iconTop, iconBot);

    if (lanes) draw_lanes(f, a, g, grey, sep, white, NAV_LANES_Y);

    draw_hints(f, a, g, NAV_BANNER_Y, orange, green, red, ink, white);
}

static void main_draw(const fig_xf_t *f, float a)
{
    if (!fig_guidance_ready()) {                          // no session yet: a quiet placeholder
        const fig_theme_t *th = fig_theme();
        fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, fig_color_dim(th->onSurface, 0.05f), a);   // the dark round backdrop
        fig_icon(f, FIG_ICON_LOCATION, FIG_REF_C, 150, FIG_ICON_SIZE_XL, th->onSurfaceVariant, a * 0.5f);
        fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待导航", f, FIG_REF_C, 250, th->onSurfaceVariant, a * 0.7f);
        return;
    }
    fig_circle(f, FIG_REF_C, FIG_REF_C, FIG_REF_C, fig_color_dim(fig_theme()->onSurface, 0.0f), a);   // the page's ground
    if (fig_guidance_stale()) {                           // data interrupted: the red ring over the last frame, no animation
        const fig_theme_t *th = fig_theme();
        ring_full(f, a, NAV_RED_R, NAV_RED_W, th->error);
        fig_text_style_t st = fig_text_scaled(&FIG_TYPE_DISPLAY_MEDIUM, 0.85f);
        fig_text_mid(&st, "NO DATA", f, NAV_CX, 300, th->error, a);
        return;
    }
    draw_still(f, a);
}

// ---------- the values that change with the phone, and their boxes ----------

static void draw_fitted(const fig_text_style_t *base, const char *s, const fig_xf_t *f, float cy,
                        fig_color_t c, float a, float max_w)
{
    if (!s[0]) return;
    if (fig_text_width(base, s) <= max_w) { fig_text_mid(base, s, f, NAV_CX, cy, c, a); return; }
    char buf[FIG_CRUISE_ROAD_MAX + 4];
    int n = prefix_bytes(base, s, max_w - fig_text_width(base, "…"));
    if (n <= 0) n = utf8_next(s, 0);
    int m = 0;
    for (int i = 0; i < n && s[i] && m < (int)sizeof buf - 4; i++) buf[m++] = s[i];
    buf[m++] = (char)0xE2; buf[m++] = (char)0x80; buf[m++] = (char)0xA6; buf[m] = 0;   // append "…"
    fig_text_mid(base, buf, f, NAV_CX, cy, c, a);
}

static void main_draw_moving(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_guidance_t *g = fig_guidance_now();
    const fig_cruise_now_t *n = fig_cruise_now();
    if (!g) return;
    fig_color_t white = th->onSurface;
    fig_color_t ink = fig_color_dim(white, 0.0f);
    fig_color_t orange = th->warning;
    fig_color_t red = th->error;
    fig_color_t grey = fig_color_dim(white, 0.42f);

    bool lanes = g->lane_n > 0;
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;
    draw_speed_block(f, a, n, over, white, red, grey, red);

    char dt[16];
    dist_text(g->dist, dt, sizeof dt);
    fig_text_style_t ds = fig_text_scaled(lanes ? &FIG_TYPE_DISPLAY_SMALL : &FIG_TYPE_DISPLAY_MEDIUM, lanes ? 1.0f : 1.0f);
    fig_text_mid(&ds, dt, f, NAV_CX, (lanes ? NAV_DIST_Y_LANE : NAV_DIST_Y) + fig_text_cap_height(&ds) / 2.0f, white, a);

    if (n && n->road[0])
        draw_fitted(&FIG_TYPE_CN_BODY_MEDIUM, n->road, f, NAV_ROAD_Y + fig_text_cap_height(&FIG_TYPE_CN_BODY_MEDIUM) / 2.0f,
                    orange, a, chord_half(NAV_ROAD_Y) * 2 * 0.86f);

    if (g->remain_m > 0 || g->remain_s > 0) {
        char trip[64];
        char hm[8];
        if (fig_guidance_arrival(hm, sizeof hm))
            snprintf(trip, sizeof trip, "剩%.1fkm · %s到达 · %d灯", g->remain_m / 1000.0, hm, g->lights);
        else
            snprintf(trip, sizeof trip, "剩%.1fkm · %d分 · %d灯", g->remain_m / 1000.0, (int)(g->remain_s / 60), g->lights);
        draw_fitted(&FIG_TYPE_CN_BODY_SMALL, trip, f, NAV_BOTTOM_Y + fig_text_cap_height(&FIG_TYPE_CN_BODY_SMALL) / 2.0f,
                    grey, a, chord_half(NAV_BOTTOM_Y) * 2 * 0.9f);
    }
    (void)ink;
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

// Each changing value keeps its own box. The rings, glyph, lanes and banners are the still part (.draw): they change
// only on a new maneuver (a full repaint) or while a ring is animating (then the whole frame redraws, which is the
// intent — a ring sweep is the largest thing on the screen).
static int main_moving_boxes(int b[][4], int max)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!fig_guidance_ready() || !g || fig_guidance_stale()) return 0;
    const fig_cruise_now_t *n = fig_cruise_now();
    bool lanes = g->lane_n > 0;
    int nb = 0;
    // speed block (+ camera sign when present)
    if (n && n->speed >= 0) {
        float sx = n->has_cam ? 200.0f : NAV_CX;
        nb = add_box(b, nb, max, sx - 70, NAV_SPEED_Y - 6, sx + 70, NAV_SPEED_Y + 60);
        if (n->has_cam) nb = add_box(b, nb, max, NAV_SIGN_X - 34, NAV_SIGN_Y - 34, NAV_SIGN_X + 34, NAV_SIGN_Y + 48);
    }
    // distance
    float dy = lanes ? NAV_DIST_Y_LANE : NAV_DIST_Y;
    nb = add_box(b, nb, max, NAV_CX - 120, dy - 6, NAV_CX + 120, dy + 60);
    // road name
    if (n && n->road[0])
        nb = add_box(b, nb, max, NAV_CX - chord_half(NAV_ROAD_Y), NAV_ROAD_Y - 6, NAV_CX + chord_half(NAV_ROAD_Y), NAV_ROAD_Y + 40);
    // trip line
    if (g->remain_m > 0 || g->remain_s > 0)
        nb = add_box(b, nb, max, NAV_CX - chord_half(NAV_BOTTOM_Y), NAV_BOTTOM_Y - 6, NAV_CX + chord_half(NAV_BOTTOM_Y), NAV_BOTTOM_Y + 34);
    return nb;
}

// ---------- the animation: advance the ring/tick values once a frame (no task, no delay) ----------

static void nav_anim_update(void)
{
    const fig_guidance_t *g = fig_guidance_now();
    if (!g || !fig_guidance_ready()) return;
    double now = fig_now();
    uint32_t v = fig_guidance_version();

    bool isS = !strcmp(g->dir, "S");
    bool ringActive = !isS && g->dist <= NAV_FAR_M;
    float rtarget = ringActive ? (float)(NAV_FAR_M - g->dist) / NAV_FAR_M : 0.0f;

    if (v != s_anim_ver) {
        s_anim_ver = v;
        float gap = (float)(now - s_last_packet);
        if (s_last_packet > 0 && gap >= 0.15f && gap <= 3.0f) s_cadence = clampf_(gap, 0.2f, 2.0f);
        s_last_packet = now;

        bool reset = !ringActive || strcmp(g->dir, s_ring_dir) != 0 || s_ring_shown > rtarget + 0.04f;  // a new approach
        snprintf(s_ring_dir, sizeof s_ring_dir, "%s", g->dir);
        if (reset) { s_ring_from = s_ring_to = rtarget; s_ring_dur = 0.0f; }
        else { s_ring_from = s_ring_shown; s_ring_to = rtarget; s_ring_start = now; s_ring_dur = s_cadence; }

        float tf = fig_guidance_trip_frac();
        if (tf < 0) { s_trip_shown = -1.0f; }
        else if (s_trip_shown < 0) { s_trip_from = s_trip_to = tf; s_trip_dur = 0.0f; s_trip_shown = tf; }
        else if (tf != s_trip_to) { s_trip_from = s_trip_shown; s_trip_to = tf; s_trip_start = now; s_trip_dur = s_cadence; }
    }
    s_ring_active = ringActive;
    s_ring_shown = s_ring_dur <= 0 ? s_ring_to
                 : clampf_(s_ring_from + (s_ring_to - s_ring_from) * (float)((now - s_ring_start) / s_ring_dur), 0.0f, 1.0f);
    if (s_trip_shown >= 0)
        s_trip_shown = s_trip_dur <= 0 ? s_trip_to
                       : clampf_(s_trip_from + (s_trip_to - s_trip_from) * (float)((now - s_trip_start) / s_trip_dur), 0.0f, 1.0f);
}

static void main_step(float dt)
{
    (void)dt;
    if (!fig_guidance_ready() || fig_guidance_stale()) return;
    nav_anim_update();
}

// ---------- the screen and the app ----------

static bool main_top_press(void)
{
    fig_nav_back();                                          // leave the HUD; the phone still owns the nav session
    return true;
}

static const fig_screen_t MAIN = {
    .name = "navigate", .app = &NAVIGATE_APP, .time = false,
    .step = main_step,
    .draw = main_draw, .draw_moving = main_draw_moving, .moving_boxes = main_moving_boxes,
    .top_press = main_top_press,
};

static void on_open(void)
{
    s_anim_ver = 0; s_last_packet = 0; s_ring_shown = 0; s_trip_shown = -1.0f; s_ring_dir[0] = 0;   // start the ring fresh
    s_text_held = true;                                     // we push: the rasteriser is ours to hand back on leaving
    fig_nav_open_from(0, 0, 0);                              // no icon-grow animation: the HUD appears in place
    fig_nav_jump(&MAIN);
}

// The HUD is a heavy-text screen (big digits, seven-segment speed, the road and trip lines): showing it grows the
// shared text rasteriser by a few hundred KB of PSRAM that no other screen needs once we are gone. on_frame runs
// every frame whatever shows, so we watch our screen leave the stack (arrive, top button, back or lock — every exit
// path) and hand that memory back once, on the frame loop between draws (fig_text_release's contract). The next text
// call anywhere re-inits it. s_text_held guards against releasing a rasteriser we never grew.
static void on_frame(float dt)
{
    (void)dt;
    if (!s_text_held) return;
    if (!fig_nav_on_stack(&MAIN)) { s_text_held = false; fig_text_release(); }
}

const fig_app_t NAVIGATE_APP = {
    .id = "navigate", .name = "导航", .icon = FIG_ICON_LOCATION, .icon_image = &NAVIGATE_ICON,
    .seed = 0x2F6BD9,
    .on_open = on_open, .on_frame = on_frame,
};
