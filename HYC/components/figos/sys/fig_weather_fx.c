// PLAN-028 / PLAN-029 / PLAN-030: the seven weather motion scenes (see fig_weather_fx.h). Deterministic particles: every position, size,
// speed and brightness is a hash of (index, channel) and the quantised animation time, so the module keeps no
// per-particle state and allocates nothing. Page time steps by 1/30 s, the dial burst by 1/15 s: a frame between two
// steps hashes the same and the OS's unchanged-frame probe skips it.
#include "fig_weather_fx.h"

#include <math.h>

#include "fig_weather.h"
#include "figos.h"                          // fig_now()

#define W 466.0f
#define C 233.0f
#define TAU (2.0f * FIG_PI)

#define PAGE_DT   (1.0f / 30.0f)
#define DIAL_DT   (1.0f / 15.0f)
#define DIAL_BURST 6.0f
#define DIAL_IN   0.35f
#define DIAL_FADE 1.0f
#define DIAL_GAIN 0.55f

// PLAN-029: the cruise/navigate background burst. 30 s long, fading in 0.6 s and out 1 s, stepped at the page's
// 1/30 s so the frames in between hash the same and the frame loop skips them.
#define BURST_DT   PAGE_DT
#define BURST_IN   0.6f
#define BURST_OUT  1.0f
#define BURST_MIN_EVERY 5.0f

// PLAN-030: the Weather page's scene plays for at most s_page_max (FIG_WFX_PAGE_SEC = 60 s), then s_page_frozen
// holds the clock on the last frame so the frame hash stays the same and the frame loop skips it.
#define STEP_GAP_S 0.25                     // a gap in a screen's .step calls longer than this means it was left

static float s_page_t, s_page_acc, s_page_elapsed;
static float s_page_max = FIG_WFX_PAGE_SEC;
static bool s_page_vis, s_page_frozen;
static int s_page_scene = FIG_WFX_NONE;
static double s_page_seen_at;
static float s_dial_t, s_dial_acc;
static bool s_dial_on, s_dial_vis;
static uint32_t s_dial_ver;
static bool s_burst_on, s_burst_vis;
static float s_burst_t, s_burst_acc, s_burst_wait;
static float s_burst_every = FIG_WFX_BURST_EVERY;
static int s_burst_scene = FIG_WFX_NONE;
static double s_burst_seen_at;

// ----- small helpers -----

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static float wrapf(float v, float m)
{
    v = fmodf(v, m);
    return v < 0 ? v + m : v;
}

// A deterministic 24-bit fraction (0…1) for particle i, property k. Channels are spaced 100 apart per scene.
static float rnd(uint32_t i, uint32_t k)
{
    uint32_t h = i * 2654435761u + k * 40503u + 0x9e3779b9u;
    h ^= h >> 15; h *= 0x2c1b3c6du;
    h ^= h >> 12; h *= 0x297a2d39u;
    h ^= h >> 15;
    return (float)(h & 0xffffffu) / 16777216.0f;
}

static void seg(const fig_xf_t *f, float a, float x0, float y0, float x1, float y1, float w, fig_color_t c, float al)
{
    if (al <= 0.004f) return;
    fig_gfx_line(FIG_X(f, x0), FIG_Y(f, y0), FIG_X(f, x1), FIG_Y(f, y1), w * f->k, c, a * al);
}

static void poly(const fig_xf_t *f, float a, const float *xy, int n, float w, fig_color_t c, float al)
{
    if (al <= 0.004f || n < 2 || n > 8) return;
    float p[2 * 8];
    for (int i = 0; i < n; i++) { p[2 * i] = FIG_X(f, xy[2 * i]); p[2 * i + 1] = FIG_Y(f, xy[2 * i + 1]); }
    fig_gfx_polyline(p, n, w * f->k, c, a * al);
}

static void disc(const fig_xf_t *f, float a, float x, float y, float r, fig_color_t c, float al)
{
    if (al <= 0.004f || r <= 0) return;
    fig_gfx_fill_circle(FIG_X(f, x), FIG_Y(f, y), r * f->k, c, a * al);
}

static void ell(const fig_xf_t *f, float a, float x, float y, float rx, float ry, fig_color_t c, float al)
{
    if (al <= 0.004f || rx <= 0 || ry <= 0) return;
    fig_gfx_fill_ellipse(FIG_X(f, x), FIG_Y(f, y), rx * f->k, ry * f->k, c, a * al);
}

// An ellipse outline (water ripple): 16 segments as a polyline, the smallest ring the toolkit has.
static void ring(const fig_xf_t *f, float a, float x, float y, float rx, float ry, float w, fig_color_t c, float al)
{
    if (al <= 0.004f || rx <= 0) return;
    float p[2 * 17];
    for (int i = 0; i <= 16; i++) {
        float th = i * (TAU / 16.0f);
        p[2 * i] = FIG_X(f, x + cosf(th) * rx);
        p[2 * i + 1] = FIG_Y(f, y + sinf(th) * ry);
    }
    fig_gfx_polyline(p, 17, w * f->k, c, a * al);
}

// A soft dot: a faint halo and a brighter core (no radial gradient in the toolkit).
static void soft_dot(const fig_xf_t *f, float a, float x, float y, float r, fig_color_t c, float al)
{
    if (al <= 0.004f) return;
    disc(f, a, x, y, r * 1.9f, c, al * 0.32f);
    disc(f, a, x, y, r * 0.62f, c, al);
}

// A glow: two stacked discs, the outer one wide and faint.
static void glow(const fig_xf_t *f, float a, float x, float y, float r, fig_color_t c, float al)
{
    if (al <= 0.004f) return;
    disc(f, a, x, y, r, c, al);
    disc(f, a, x, y, r * 0.55f, c, al * 0.6f);
}

// The page's vertical gradient as 8 opaque horizontal bands: every pixel is written once (no full-screen blends).
static void bg_grad(const fig_xf_t *f, float a, uint32_t top, uint32_t bot)
{
    const fig_color_t c0 = fig_hex(top), c1 = fig_hex(bot);
    for (int i = 0; i < 8; i++) {
        float y0 = i * (W / 8.0f), y1 = (i + 1) * (W / 8.0f);
        fig_color_t c = fig_color_mix(c0, c1, (i + 0.5f) / 8.0f);
        fig_gfx_fill_rect((int)floorf(FIG_X(f, 0)), (int)floorf(FIG_Y(f, y0)),
                          (int)ceilf(W * f->k), (int)ceilf((y1 - y0) * f->k) + 1, c, a);
    }
}

static void full_flash(const fig_xf_t *f, float a, fig_color_t c, float al)
{
    if (al <= 0.004f) return;
    fig_gfx_fill_rect((int)floorf(FIG_X(f, 0)), (int)floorf(FIG_Y(f, 0)),
                      (int)ceilf(W * f->k) + 1, (int)ceilf(W * f->k) + 1, c, a * al);
}

// ----- scene, palette, density -----

int fig_weather_fx_scene(void)
{
    const fig_weather_now_t *n = fig_weather_now();
    if (!n) return FIG_WFX_NONE;
    switch (n->icon) {
    case 0: return FIG_WFX_SUNNY;
    case 10: return FIG_WFX_NIGHT;
    case 1: case 11: return FIG_WFX_CLOUDY;
    case 3: return FIG_WFX_RAIN;
    case 4: return FIG_WFX_HEAVY;
    case 5: return FIG_WFX_THUNDER;
    case 6: return FIG_WFX_SNOW;
    default: return FIG_WFX_NONE;      // 阴/雾/雨夹雪/沙尘: no scene (PLAN-028 §1)
    }
}

static const uint32_t INK[7] = { 0xfff8ec, 0xf2f6ff, 0xf4f8ff, 0xeef6ff, 0xf0f7ff, 0xf0f3ff, 0xf2fbff };
static const uint32_t ACC[7] = { 0xffd68c, 0xbcd4ff, 0xd8e4f2, 0x9cc8ff, 0x8fbdf5, 0xc6d4ff, 0xd6ecff };
static const uint32_t FLOOR[7] = { 0x070402, 0x02040a, 0x070f1b, 0x040912, 0x030811, 0x020308, 0x040a16 };

fig_color_t fig_weather_fx_ink(void)
{
    int sc = fig_weather_fx_scene();
    return fig_hex(sc >= 0 ? INK[sc] : 0xffffff);
}

fig_color_t fig_weather_fx_accent(void)
{
    int sc = fig_weather_fx_scene();
    return fig_hex(sc >= 0 ? ACC[sc] : 0xffffff);
}

fig_color_t fig_weather_fx_floor(void)
{
    int sc = fig_weather_fx_scene();
    return fig_hex(sc >= 0 ? FLOOR[sc] : 0x000000);
}

// Rain/snow density from the first hourly pop of #W: 0.45 (pop 0) … 1.0 (pop 100); 0.5 when no hours.
static float pop_k(void)
{
    const fig_weather_now_t *n = fig_weather_now();
    int pop = (n && n->count > 0) ? (int)n->hours[0].pop : 50;
    return 0.45f + 0.55f * clampf((float)pop, 0.0f, 100.0f) / 100.0f;
}

// ----- particle layers shared by the page and the dial -----

#define RIM_IN   118.0f
#define RIM_OUT  194.0f

// Dial mask: 0 inside RIM_IN, 1 outside RIM_OUT, smooth between (keeps the dial's centre clear of particles).
static float rimf(float x, float y)
{
    float dx = x - C, dy = y - C;
    float d = sqrtf(dx * dx + dy * dy);
    float v = (d - RIM_IN) / (RIM_OUT - RIM_IN);
    if (v <= 0) return 0;
    if (v >= 1) return 1;
    return v * v * (3 - 2 * v);
}

// Slanted rain: n drops, every front_div-th one in the front pass. Dial mode masks by the drop's midpoint radius.
static void rain_layer(const fig_xf_t *f, float a, float t, float dens, int n, uint32_t salt, int front_div,
                       float len0, float len1, float sp0, float sp1, float slope, fig_color_t col,
                       float amul, bool front, bool dial)
{
    for (int i = 0; i < n; i++) {
        if (((i % front_div) == 0) != front) continue;
        if (rnd((uint32_t)i, salt + 1) > dens) continue;
        float x = -50.0f + rnd((uint32_t)i, salt + 2) * (W + 80.0f);
        float y0 = rnd((uint32_t)i, salt + 3) * (W + 170.0f) - 80.0f;
        float len = len0 + rnd((uint32_t)i, salt + 4) * (len1 - len0);
        float sp = sp0 + rnd((uint32_t)i, salt + 5) * (sp1 - sp0);
        float al = (0.16f + rnd((uint32_t)i, salt + 6) * 0.34f) * amul;
        float ww = 0.9f + rnd((uint32_t)i, salt + 7) * 1.0f;
        float y = wrapf(y0 + t * sp, W + 170.0f) - 85.0f;
        float x2 = x + len * slope, y2 = y + len;
        if (dial) {
            float m = rimf((x + x2) * 0.5f, (y + y2) * 0.5f);
            if (m <= 0.004f) continue;
            al *= 0.85f * m;
        }
        seg(f, a, x, y, x2, y2, ww, col, al);
    }
}

// Snow: three layers (far specks, mid soft dots, near soft big flakes drawn in the front pass), swaying sideways.
static void snow_layer(const fig_xf_t *f, float a, float t, float dens, int n, uint32_t salt, bool front, bool dial)
{
    const fig_color_t col = fig_hex(0xf0f8ff);
    for (int i = 0; i < n; i++) {
        if (rnd((uint32_t)i, salt + 1) > dens) continue;
        float lr = rnd((uint32_t)i, salt + 2), lr2 = rnd((uint32_t)i, salt + 3);
        int layer = lr < 0.45f ? 0 : lr < 0.75f ? 1 : 2;
        if ((layer == 2) != front) continue;
        float r = layer == 0 ? 1.0f + lr2 * 1.1f : layer == 1 ? 1.8f + lr2 * 1.4f : 3.0f + lr2 * 2.4f;
        float sp = layer == 0 ? 22.0f + rnd((uint32_t)i, salt + 4) * 18.0f
                 : layer == 1 ? 42.0f + rnd((uint32_t)i, salt + 4) * 28.0f
                              : 66.0f + rnd((uint32_t)i, salt + 4) * 40.0f;
        float bx = -20.0f + rnd((uint32_t)i, salt + 5) * (W + 40.0f);
        float by = rnd((uint32_t)i, salt + 6) * (W + 40.0f);
        float sw = 10.0f + rnd((uint32_t)i, salt + 7) * 22.0f;
        float swsp = 0.35f + rnd((uint32_t)i, salt + 8) * 0.55f;
        float ph = rnd((uint32_t)i, salt + 9) * TAU;
        float al = layer == 0 ? 0.35f + rnd((uint32_t)i, salt + 10) * 0.25f
                 : layer == 1 ? 0.55f + rnd((uint32_t)i, salt + 10) * 0.30f
                              : 0.55f + rnd((uint32_t)i, salt + 10) * 0.35f;
        float y = wrapf(by + t * sp, W + 40.0f) - 20.0f;
        float x = wrapf(bx + sinf(t * swsp + ph) * sw * 1.4f, W + 30.0f) - 15.0f;
        float m = dial ? rimf(x, y) * 0.85f : 1.0f;
        if (m <= 0.004f) continue;
        if (front) {
            soft_dot(f, a, x, y, r * 1.6f, col, al * 0.55f * m);
            disc(f, a, x, y, r, col, al * m);
        } else if (layer == 1) {
            soft_dot(f, a, x, y, r * 1.8f, col, al * m);
        } else {
            disc(f, a, x, y, r, col, al * m);
        }
    }
}

// A cloud blob as two low-alpha ellipses (the page's translucent cloud layer).
static void cloud_blob(const fig_xf_t *f, float a, float x, float y, float s, float al, fig_color_t c)
{
    ell(f, a, x, y, 78.0f * s, 30.0f * s, c, al);
    ell(f, a, x - 30.0f * s, y + 8.0f * s, 46.0f * s, 20.0f * s, c, al * 0.8f);
}

// Thunderstorm flash: three pulses every 3.8 s (main strike, after-flash, weaker tail), as in the mockup.
static float thunder_flash(float t)
{
    float lt = wrapf(t + 3.58f, 3.8f);
    if (lt < 0.07f) return 1.0f - lt / 0.07f * 0.15f;
    if (lt > 0.15f && lt < 0.22f) return 0.72f;
    if (lt > 0.31f && lt < 0.36f) return 0.40f;
    return 0;
}

// The fixed bolt and its branch (mockup coordinates, behind the UI).
static const float BOLT[] = { 304, 78, 296, 118, 310, 142, 286, 184, 296, 208, 262, 272 };
static const float BRANCH[] = { 310, 142, 332, 170, 326, 194 };

// ----- the page: back (background, motifs, back particles) and front (front particles, lightning) -----

// The background layer at animation time t: shared by the Weather page (its own clock) and the cruise/navigate
// burst (its own 30 s clock). Opaque 8-band gradient + motifs + back particles; no front layer, no lightning flash.
static void scene_back(const fig_xf_t *f, float a, float t)
{
    int sc = fig_weather_fx_scene();
    if (sc < 0 || a <= 0.004f) return;
    float dens = pop_k();
    switch (sc) {
    case FIG_WFX_SUNNY: {
        bg_grad(f, a, 0x22160a, 0x070402);
        // A soft sun from stacked layers (no gradient API): a wide warm halo whose discs thicken towards the
        // centre, a small layered core, and twelve thin rays that fade outwards over four segments each.
        // (The canvas mockup's radial-gradient disc and tapered beams become concentric alpha steps here.)
        disc(f, a, 120, 380, 100, fig_hex(0xff783c), 0.05f);          // low warm haze bottom-left
        const fig_color_t halo = fig_hex(0xffb04a);
        disc(f, a, 328, 118, 150, halo, 0.035f);
        disc(f, a, 328, 118, 122, halo, 0.047f);
        disc(f, a, 328, 118, 96, halo, 0.059f);
        disc(f, a, 328, 118, 72, halo, 0.071f);
        disc(f, a, 328, 118, 50, halo, 0.083f);
        const fig_color_t core = fig_hex(0xfff0c4);
        disc(f, a, 328, 118, 32, core, 0.20f);
        disc(f, a, 328, 118, 24, core, 0.42f);
        disc(f, a, 328, 118, 16, core, 0.90f);
        // rotating thin rays: four short segments each, alpha and width fall towards the tip
        const fig_color_t ray = fig_hex(0xffd68c);
        const float rot = t * 0.035f, pulse = 0.88f + 0.12f * sinf(t * 0.8f);
        for (int i = 0; i < 12; i++) {
            float ang = rot + i * (TAU / 12.0f), ca = cosf(ang), sa = sinf(ang);
            for (int k = 0; k < 4; k++) {
                float r0 = 48 + k * 15, r1 = r0 + 15 * pulse;
                seg(f, a, 328 + ca * r0, 118 + sa * r0, 328 + ca * r1, 118 + sa * r1,
                    3.2f - k * 0.5f, ray, 0.13f * (1.0f - k * 0.27f));
            }
        }
        // floating warm motes
        for (int i = 0; i < 16; i++) {
            float bx = 50 + rnd((uint32_t)i, 100) * (W - 100);
            float by = rnd((uint32_t)i, 101) * W;
            float sp = 6 + rnd((uint32_t)i, 102) * 14;
            float swa = 8 + rnd((uint32_t)i, 103) * 16, sw = 0.25f + rnd((uint32_t)i, 104) * 0.5f;
            float ph = rnd((uint32_t)i, 105) * TAU;
            float r = 2.4f + rnd((uint32_t)i, 106) * 2.6f;
            float al = 0.16f + rnd((uint32_t)i, 107) * 0.28f;
            float y = wrapf(by - t * sp, W + 40) - 20;
            float x = bx + sinf(t * sw + ph) * swa;
            soft_dot(f, a, x, y, r, fig_hex(0xffd68c), al * (0.65f + 0.35f * sinf(t * 1.4f + ph)));
        }
        break;
    }
    case FIG_WFX_NIGHT: {
        bg_grad(f, a, 0x09182e, 0x02040a);
        // stars: scattered in the disc, larger ones with a halo
        for (int i = 0; i < 64; i++) {
            float ang = rnd((uint32_t)i, 200) * TAU, rad = sqrtf(rnd((uint32_t)i, 201)) * 222;
            float x = C + cosf(ang) * rad, y = C + sinf(ang) * rad;
            float r = 0.6f + rnd((uint32_t)i, 202) * rnd((uint32_t)i, 203) * 2.0f;
            float al = 0.35f + rnd((uint32_t)i, 204) * 0.55f;
            float sp = 0.5f + rnd((uint32_t)i, 205) * 2.1f, ph = rnd((uint32_t)i, 206) * TAU;
            bool warm = rnd((uint32_t)i, 207) > 0.8f;
            fig_color_t col = warm ? fig_hex(0xffe2b4) : fig_hex(0xc4daff);
            float k = al * (0.45f + 0.55f * (0.55f + 0.45f * sinf(t * sp + ph)));
            if (r > 1.5f) soft_dot(f, a, x, y, r * 3.0f, col, k * 0.40f);
            disc(f, a, x, y, r, warm ? fig_hex(0xffecdc) : fig_hex(0xe2eeff), k);
        }
        // crescent moon
        glow(f, a, 330, 116, 70, fig_hex(0xf0e8c8), 0.10f);
        disc(f, a, 330, 116, 30, fig_hex(0xf4ebc9), 0.95f);
        disc(f, a, 344, 107, 27, fig_hex(0x081526), 1.0f);
        // shooting star every 5.2 s
        float lt = wrapf(t, 5.2f);
        if (lt < 0.62f) {
            float p = lt / 0.62f, hx = 70 + 150 * p, hy = 78 + 74 * p;
            seg(f, a, hx - 150 * 0.34f, hy - 74 * 0.34f, hx, hy, 2.2f, fig_hex(0xffffff), 0.85f * (1 - p));
            soft_dot(f, a, hx, hy, 4.0f, fig_hex(0xffffff), 0.70f * (1 - p));
        }
        // fireflies low over the screen
        for (int i = 0; i < 5; i++) {
            float bx = 70 + rnd((uint32_t)i, 210) * 330, by = 300 + rnd((uint32_t)i, 211) * 110;
            float ph = rnd((uint32_t)i, 212) * TAU, sp = 0.3f + rnd((uint32_t)i, 213) * 0.4f;
            float x = bx + sinf(t * sp + ph) * 16, y = by + cosf(t * sp * 0.8f + ph) * 10;
            float al = 0.25f + 0.30f * (0.5f + 0.5f * sinf(t * 1.6f + ph));
            soft_dot(f, a, x, y, 3.0f, fig_hex(0xc6ec96), al);
        }
        break;
    }
    case FIG_WFX_CLOUDY: {
        bg_grad(f, a, 0x13243a, 0x070f1b);
        glow(f, a, 350, 110, 120, fig_hex(0xffd69c), 0.09f);
        for (int i = 0; i < 3; i++) {
            float s = 0.8f + rnd((uint32_t)i, 300) * 0.7f;
            float sp = (i % 2 ? -1.0f : 1.0f) * (6.0f + rnd((uint32_t)i, 301) * 10.0f);
            float x = wrapf(rnd((uint32_t)i, 302) * (W + 260) + sp * t, W + 280) - 140;
            float y = 70.0f + rnd((uint32_t)i, 303) * 230.0f + sinf(t * 0.12f + rnd((uint32_t)i, 304) * TAU) * 6.0f;
            float al = 0.05f + rnd((uint32_t)i, 305) * 0.05f;
            cloud_blob(f, a, x, y, s, al, fig_hex(0xd6e4f4));
        }
        break;
    }
    case FIG_WFX_RAIN: {
        bg_grad(f, a, 0x0d1b2d, 0x040912);
        glow(f, a, C, 40, 120, fig_hex(0x6088b8), 0.08f);
        rain_layer(f, a, t, dens, 56, 400, 4, 14, 32, 260, 480, 0.19f, fig_hex(0xbadcff), 0.85f, false, false);
        // ripples near the bottom arc
        static const float RX[3] = { 160, 236, 304 }, RY[3] = { 392, 400, 390 };
        for (int i = 0; i < 3; i++) {
            float ph = wrapf(t * 0.85f + i * 0.34f, 1.0f);
            float rx = 5 + ph * 24;
            ring(f, a, RX[i], RY[i], rx, rx * 0.34f, 1.4f, fig_hex(0xa8d0f8), (1 - ph) * 0.38f);
        }
        break;
    }
    case FIG_WFX_HEAVY: {
        bg_grad(f, a, 0x0d1e34, 0x030811);
        glow(f, a, 180, 30, 130, fig_hex(0x4870a4), 0.12f);
        // fine wind-driven mist
        rain_layer(f, a, t, 1.0f, 14, 520, 2, 10, 22, 560, 780, 0.26f, fig_hex(0xb6d8ff), 0.35f, false, false);
        rain_layer(f, a, t, dens, 76, 500, 3, 24, 48, 420, 680, 0.26f, fig_hex(0xb6d8ff), 0.85f, false, false);
        // splashes near the bottom
        for (int i = 0; i < 5; i++) {
            float px = 105 + (float)((i * 67 + 11) % 256), py = 372 + (float)((i * 19) % 44);
            float ph = wrapf(t * 2.2f + i * 0.37f, 1.0f);
            float rr = 3 + ph * 11;
            ring(f, a, px, py, rr, rr * 0.34f, 1.2f, fig_hex(0xbee0ff), (1 - ph) * 0.42f);
            if (ph < 0.5f) {
                disc(f, a, px - 3 - ph * 8, py - ph * 12, 1.3f, fig_hex(0xd2e8ff), (0.5f - ph) * 0.9f);
                disc(f, a, px + 3 + ph * 7, py - ph * 9, 1.1f, fig_hex(0xd2e8ff), (0.5f - ph) * 0.9f);
            }
        }
        break;
    }
    case FIG_WFX_THUNDER: {
        bg_grad(f, a, 0x0a0f20, 0x020308);
        glow(f, a, 300, 70, 130, fig_hex(0x505c96), 0.10f);
        for (int i = 0; i < 3; i++) {
            float s = 1.0f + rnd((uint32_t)i, 600) * 0.6f;
            float sp = 6.0f + rnd((uint32_t)i, 601) * 8.0f;
            float x = wrapf(120.0f + rnd((uint32_t)i, 602) * 420 + sp * t + 100, W + 300) - 140;
            float y = 55.0f + rnd((uint32_t)i, 603) * 55.0f;
            cloud_blob(f, a, x, y, s, 0.16f, fig_hex(0x364060));
        }
        glow(f, a, 300, 120, 60, fig_hex(0x7890d2), 0.07f);
        poly(f, a, BOLT, 6, 2.2f, fig_hex(0xc8dcff), 0.16f);
        poly(f, a, BRANCH, 3, 1.4f, fig_hex(0xc8dcff), 0.12f);
        rain_layer(f, a, t, dens, 64, 620, 4, 22, 42, 480, 720, 0.23f, fig_hex(0xb0cef6), 0.80f, false, false);
        break;
    }
    case FIG_WFX_SNOW: {
        bg_grad(f, a, 0x0d1e38, 0x040a16);
        glow(f, a, 110, 100, 130, fig_hex(0xa4c6ff), 0.07f);
        snow_layer(f, a, t, dens, 48, 700, false, false);
        break;
    }
    default: break;
    }
}

void fig_weather_fx_page_back(const fig_xf_t *f, float a)
{
    scene_back(f, a, s_page_t);
}

// The home tile: the same background art as the page, frozen at a fixed time (8 s keeps the night scene past its
// shooting-star window and gives the rain ripples and snow a settled phase). Constant time means the tile's frame
// hash never changes, so the frame loop draws it only when the pager moves or the weather changes.
void fig_weather_fx_tile_back(const fig_xf_t *f, float a) { scene_back(f, a, 8.0f); }

void fig_weather_fx_page_front(const fig_xf_t *f, float a)
{
    int sc = fig_weather_fx_scene();
    if (sc < 0 || a <= 0.004f) return;
    float t = s_page_t, dens = pop_k();
    switch (sc) {
    case FIG_WFX_CLOUDY: {
        float x = wrapf(80 + t * 16, W + 260) - 120;
        ell(f, a, x, 300, 90, 26, fig_hex(0xe6f0fc), 0.04f);
        break;
    }
    case FIG_WFX_RAIN:
        rain_layer(f, a, t, dens, 56, 400, 4, 14, 32, 260, 480, 0.19f, fig_hex(0xbadcff), 1.05f, true, false);
        break;
    case FIG_WFX_HEAVY:
        rain_layer(f, a, t, dens, 76, 500, 3, 24, 48, 420, 680, 0.26f, fig_hex(0xb6d8ff), 1.05f, true, false);
        break;
    case FIG_WFX_THUNDER: {
        rain_layer(f, a, t, dens, 64, 620, 4, 22, 42, 480, 720, 0.23f, fig_hex(0xb0cef6), 1.0f, true, false);
        float fl = s_page_frozen ? 0.0f : thunder_flash(t);    // PLAN-030: never freeze on a white flash frame
        if (fl > 0) {
            full_flash(f, a, fig_hex(0xd0e0ff), fl * 0.36f);
            poly(f, a, BOLT, 6, 3.2f, fig_hex(0xffffff), 0.30f + fl * 0.70f);
            poly(f, a, BRANCH, 3, 1.8f, fig_hex(0xffffff), 0.20f + fl * 0.60f);
        }
        break;
    }
    case FIG_WFX_SNOW:
        snow_layer(f, a, t, dens, 48, 700, true, false);
        break;
    default: break;
    }
}

// ----- the page clock (PLAN-030: at most one minute per play, then frozen) -----

void fig_weather_fx_page_step(float dt, bool visible)
{
    int sc = fig_weather_fx_scene();
    if (!visible || sc < 0) {                   // left the page, no data or no scene: forget the play
        s_page_vis = false;
        s_page_frozen = false;
        s_page_scene = FIG_WFX_NONE;
        s_page_t = 0;
        s_page_acc = 0;
        s_page_elapsed = 0;
        return;
    }
    // A screen that is not on top is not stepped at all, so a gap between calls means this is a fresh entry
    // (the visible flag alone cannot see the leave).
    double now = fig_now();
    bool fresh = !s_page_vis || sc != s_page_scene || now - s_page_seen_at > STEP_GAP_S;
    s_page_seen_at = now;
    if (fresh) {                                // entered the page, or the scene changed while on it: fresh play
        s_page_vis = true;
        s_page_scene = sc;
        s_page_t = 0;
        s_page_acc = 0;
        s_page_elapsed = 0;
        s_page_frozen = false;
    }
    if (s_page_frozen && s_page_elapsed < s_page_max) s_page_frozen = false;   // bench: cap raised again
    if (s_page_frozen || !(dt > 0)) return;
    if (dt > 0.25f) dt = 0.25f;
    s_page_elapsed += dt;
    s_page_acc += dt;
    for (int n = 0; n < 8 && s_page_acc >= PAGE_DT; n++) { s_page_acc -= PAGE_DT; s_page_t += PAGE_DT; }
    if (s_page_elapsed >= s_page_max) s_page_frozen = true;     // hold this frame: no more stepping, static hash
}

bool fig_weather_fx_page_frozen(void)
{
    return s_page_frozen && fig_weather_fx_scene() >= 0;
}

void fig_weather_fx_page_status(float *t, bool *frozen, float *rest, float *sec)
{
    if (t) *t = s_page_t;
    if (frozen) *frozen = s_page_frozen;
    if (rest) *rest = s_page_frozen ? 0.0f : (s_page_max > s_page_elapsed ? s_page_max - s_page_elapsed : 0.0f);
    if (sec) *sec = s_page_max;
}

void fig_weather_fx_page_set_sec(float sec)
{
    if (sec < 1.0f) sec = 1.0f;
    if (sec > 3600.0f) sec = 3600.0f;
    s_page_max = sec;
}

// ----- the cruise / navigate background burst (PLAN-029) -----

static void burst_start(void)
{
    s_burst_on = true;
    s_burst_t = 0;
    s_burst_acc = 0;
    s_burst_wait = 0;
}

void fig_weather_fx_burst_step(float dt, bool visible)
{
    int sc = fig_weather_fx_scene();
    if (!visible || sc < 0) {           // left the page, placeholder/stale, no data or no scene: stop and forget
        s_burst_on = false;
        s_burst_vis = false;
        s_burst_acc = 0;
        s_burst_wait = 0;
        s_burst_scene = FIG_WFX_NONE;
        return;
    }
    // A screen that is not on top is not stepped at all: a gap between calls means the page came (back) to the
    // front, so it plays at once just like the first entry (the visible flag alone cannot see the leave).
    double now = fig_now();
    bool fresh = !s_burst_vis || now - s_burst_seen_at > STEP_GAP_S;
    s_burst_seen_at = now;
    if (fresh) {                        // the page came to the front: play at once
        s_burst_vis = true;
        s_burst_scene = sc;
        burst_start();
    } else if (sc != s_burst_scene) {   // the weather scene changed while on the page: replay with the new one
        s_burst_scene = sc;
        burst_start();
    }
    if (!(dt > 0)) return;
    if (dt > 0.25f) dt = 0.25f;
    if (!s_burst_on) {                  // resting: count towards the next periodic burst
        s_burst_wait += dt;
        if (s_burst_wait >= s_burst_every) burst_start();
        return;
    }
    s_burst_acc += dt;
    for (int n = 0; n < 8 && s_burst_acc >= BURST_DT; n++) { s_burst_acc -= BURST_DT; s_burst_t += BURST_DT; }
    if (s_burst_t >= FIG_WFX_BURST_SEC) s_burst_on = false;
}

static float burst_env(void)
{
    if (!s_burst_on || s_burst_t >= FIG_WFX_BURST_SEC) return 0;
    float in = clampf(s_burst_t / BURST_IN, 0.0f, 1.0f);
    float out = clampf((FIG_WFX_BURST_SEC - s_burst_t) / BURST_OUT, 0.0f, 1.0f);
    return in * out;
}

bool fig_weather_fx_burst_on(void)
{
    return s_burst_on && fig_weather_fx_scene() >= 0;
}

float fig_weather_fx_burst_env(void)
{
    return s_burst_on ? burst_env() : 0;
}

void fig_weather_fx_burst_draw(const fig_xf_t *f, float a)
{
    if (!s_burst_on) return;
    float env = burst_env();
    if (env <= 0.004f || a <= 0.004f) return;
    scene_back(f, a * env, s_burst_t);
}

void fig_weather_fx_burst_trigger(void)
{
    if (fig_weather_fx_scene() < 0) return;
    burst_start();
}

void fig_weather_fx_burst_set_every(float sec)
{
    if (sec < BURST_MIN_EVERY) sec = BURST_MIN_EVERY;
    s_burst_every = sec;
}

void fig_weather_fx_burst_status(bool *on, float *t, float *rest, float *every)
{
    if (on) *on = s_burst_on;
    if (t) *t = s_burst_on ? s_burst_t : 0;
    if (rest) *rest = s_burst_on ? 0.0f : (s_burst_every > s_burst_wait ? s_burst_every - s_burst_wait : 0.0f);
    if (every) *every = s_burst_every;
}

// ----- the dial burst -----

void fig_weather_fx_dial_step(float dt, bool visible)
{
    int sc = fig_weather_fx_scene();
    if (!visible || sc < 0) {
        s_dial_on = false;
        s_dial_vis = false;
        s_dial_acc = 0;
        return;
    }
    uint32_t ver = fig_weather_version();
    if (!s_dial_vis || ver != s_dial_ver) {     // the face came (back) to rest, or the weather changed: start a burst
        s_dial_vis = true;
        s_dial_ver = ver;
        s_dial_t = 0;
        s_dial_acc = 0;
        s_dial_on = true;
    }
    if (!s_dial_on) return;
    if (!(dt > 0)) return;
    if (dt > 0.25f) dt = 0.25f;
    s_dial_acc += dt;
    for (int n = 0; n < 4 && s_dial_acc >= DIAL_DT; n++) { s_dial_acc -= DIAL_DT; s_dial_t += DIAL_DT; }
    if (s_dial_t >= DIAL_BURST) s_dial_on = false;
}

static float dial_env(void)
{
    if (!s_dial_on || s_dial_t >= DIAL_BURST) return 0;
    float in = clampf(s_dial_t / DIAL_IN, 0.0f, 1.0f);
    float out = clampf((DIAL_BURST - s_dial_t) / DIAL_FADE, 0.0f, 1.0f);
    return in * out;
}

void fig_weather_fx_dial_draw(const fig_xf_t *f, float a)
{
    if (!s_dial_on) return;
    int sc = fig_weather_fx_scene();
    float env = dial_env();
    if (sc < 0 || env <= 0.004f || a <= 0.004f) return;
    float t = s_dial_t;
    float aa = a * env * DIAL_GAIN;
    float dens = (sc == FIG_WFX_RAIN || sc == FIG_WFX_HEAVY || sc == FIG_WFX_THUNDER || sc == FIG_WFX_SNOW) ? pop_k() : 1.0f;
    switch (sc) {
    case FIG_WFX_SUNNY: {
        const fig_color_t c = fig_hex(0xffd68c);
        for (int i = 0; i < 10; i++) {
            float bx = 50 + rnd((uint32_t)i, 100) * (W - 100);
            float by = rnd((uint32_t)i, 101) * W;
            float sp = 6 + rnd((uint32_t)i, 102) * 14;
            float swa = 8 + rnd((uint32_t)i, 103) * 16, sw = 0.25f + rnd((uint32_t)i, 104) * 0.5f;
            float ph = rnd((uint32_t)i, 105) * TAU;
            float r = 2.4f + rnd((uint32_t)i, 106) * 2.6f;
            float al = 0.16f + rnd((uint32_t)i, 107) * 0.28f;
            float y = wrapf(by - t * sp, W + 40) - 20;
            float x = bx + sinf(t * sw + ph) * swa;
            float m = rimf(x, y);
            if (m <= 0.004f) continue;
            soft_dot(f, aa, x, y, r, c, al * (0.65f + 0.35f * sinf(t * 1.4f + ph)) * m);
        }
        break;
    }
    case FIG_WFX_NIGHT: {
        for (int i = 0; i < 32; i++) {
            float ang = rnd((uint32_t)i, 200) * TAU, rad = sqrtf(rnd((uint32_t)i, 201)) * 222;
            float x = C + cosf(ang) * rad, y = C + sinf(ang) * rad;
            float m = rimf(x, y);
            if (m <= 0.004f) continue;
            float r = 0.6f + rnd((uint32_t)i, 202) * rnd((uint32_t)i, 203) * 2.0f;
            float al = 0.35f + rnd((uint32_t)i, 204) * 0.55f;
            float sp = 0.5f + rnd((uint32_t)i, 205) * 2.1f, ph = rnd((uint32_t)i, 206) * TAU;
            bool warm = rnd((uint32_t)i, 207) > 0.8f;
            fig_color_t col = warm ? fig_hex(0xffe2b4) : fig_hex(0xc4daff);
            float k = al * (0.45f + 0.55f * (0.55f + 0.45f * sinf(t * sp + ph))) * m;
            if (r > 1.5f) soft_dot(f, aa, x, y, r * 3.0f, col, k * 0.40f);
            disc(f, aa, x, y, r, warm ? fig_hex(0xffecdc) : fig_hex(0xe2eeff), k);
        }
        for (int i = 0; i < 4; i++) {
            float bx = 70 + rnd((uint32_t)i, 210) * 330, by = 300 + rnd((uint32_t)i, 211) * 110;
            float ph = rnd((uint32_t)i, 212) * TAU, sp = 0.3f + rnd((uint32_t)i, 213) * 0.4f;
            float x = bx + sinf(t * sp + ph) * 16, y = by + cosf(t * sp * 0.8f + ph) * 10;
            float m = rimf(x, y);
            if (m <= 0.004f) continue;
            soft_dot(f, aa, x, y, 3.0f, fig_hex(0xc6ec96), (0.25f + 0.30f * (0.5f + 0.5f * sinf(t * 1.6f + ph))) * m);
        }
        break;
    }
    case FIG_WFX_CLOUDY: {
        const fig_color_t c = fig_hex(0xd6e4f4);
        for (int i = 0; i < 10; i++) {
            float dir = (i & 1) ? -1.0f : 1.0f;
            float x = wrapf(rnd((uint32_t)i, 300) * (W + 120) + dir * (4 + rnd((uint32_t)i, 301) * 6) * t, W + 140) - 70;
            float y = 40 + rnd((uint32_t)i, 302) * 386;
            float m = rimf(x, y);
            if (m <= 0.004f) continue;
            ell(f, aa, x, y, 24 + rnd((uint32_t)i, 303) * 18, 8 + rnd((uint32_t)i, 304) * 6, c,
                (0.05f + rnd((uint32_t)i, 305) * 0.06f) * m);
        }
        break;
    }
    case FIG_WFX_RAIN:
        rain_layer(f, aa, t, dens, 30, 400, 4, 14, 32, 260, 480, 0.19f, fig_hex(0xbadcff), 0.95f, false, true);
        rain_layer(f, aa, t, dens, 30, 400, 4, 14, 32, 260, 480, 0.19f, fig_hex(0xbadcff), 1.05f, true, true);
        break;
    case FIG_WFX_HEAVY: {
        rain_layer(f, aa, t, dens, 42, 500, 3, 24, 48, 420, 680, 0.26f, fig_hex(0xb6d8ff), 0.95f, false, true);
        rain_layer(f, aa, t, dens, 42, 500, 3, 24, 48, 420, 680, 0.26f, fig_hex(0xb6d8ff), 1.05f, true, true);
        for (int i = 0; i < 3; i++) {
            float px = 170 + i * 32, py = 398 + i * 8;
            float m = rimf(px, py);
            if (m <= 0.004f) continue;
            float ph = wrapf(t * 2.2f + i * 0.45f, 1.0f);
            float rr = 3 + ph * 11;
            ring(f, aa, px, py, rr, rr * 0.34f, 1.2f, fig_hex(0xbee0ff), (1 - ph) * 0.42f * m);
        }
        break;
    }
    case FIG_WFX_THUNDER: {
        rain_layer(f, aa, t, dens, 36, 620, 4, 22, 42, 480, 720, 0.23f, fig_hex(0xb0cef6), 0.9f, false, true);
        rain_layer(f, aa, t, dens, 36, 620, 4, 22, 42, 480, 720, 0.23f, fig_hex(0xb0cef6), 1.0f, true, true);
        float fl = thunder_flash(t);
        if (fl > 0) full_flash(f, aa, fig_hex(0xd0e0ff), fl * 0.10f);
        break;
    }
    case FIG_WFX_SNOW:
        snow_layer(f, aa, t, dens, 28, 700, false, true);
        snow_layer(f, aa, t, dens, 28, 700, true, true);
        break;
    default: break;
    }
}
