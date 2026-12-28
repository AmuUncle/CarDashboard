// Cruise: MotoNav's cruise dashboard on figOS. It reads the BLE snapshot in fig_cruise and the weather snapshot in
// fig_weather; it never starts a network request. The background is drawn through fig_image_* (RGB565 → the figOS
// raster), the speed uses the DSEG7 role with the source firmware's ten-pass outline/shadow. The background, pill
// backgrounds and blinking glow are in .draw (the frame's still hash); every value the phone pushes lives in
// .draw_moving with its own small box, so a changing speed repaints a few rectangles instead of the whole screen.
#include "cruise.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define FIG_GLOW_SEGMENTS 34105
#define FIG_MARQUEE_SPEED 20.0f       // reference px/s (MotoNav NavigationPage.h)
#define FIG_MARQUEE_HOLD  1.0f        // the new text rests before it scrolls
#define FIG_MARQUEE_GAP   16.0f       // the repeat's inter-text gap
#define FIG_MARQUEE_TAIL  0.6f        // the pause at the end of one loop
#define FIG_MARQUEE_SCALE 0.72f        // capsule text: 80% of CN_BODY_MEDIUM
#define FIG_WEATHER_DX   (-30.0f)     // weather card's horizontal shift (reference px)

static const fig_screen_t MAIN;

static double marquee_at, marquee_offset;
static char marquee_text[FIG_CRUISE_ROAD_MAX + 1];
static bool marquee_warn;
static double exit_at;

// ---------- helpers ----------

static bool no_data(void)
{
    return !fig_cruise_now() || fig_cruise_stale();
}

static int utf8_next(const char *s, int i)
{
    unsigned char c = (unsigned char)s[i];
    if (!c) return i;
    if (c < 0x80) return i + 1;
    if ((c & 0xE0) == 0xC0) return i + 2;
    if ((c & 0xF0) == 0xE0) return i + 3;
    return i + 4;
}

/// Largest whole-character prefix no wider than max_w (panel px for an already-scaled style).
static int prefix_width(const fig_text_style_t *st, const char *s, float max_w)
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

static void sync_marquee(const fig_cruise_now_t *n)
{
    const char *s = n && n->warn[0] ? n->warn : (n ? n->road : "");
    bool warn = n && n->warn[0];
    if (warn != marquee_warn || strcmp(s, marquee_text) != 0) {
        snprintf(marquee_text, sizeof marquee_text, "%s", s);
        marquee_warn = warn;
        marquee_at = fig_now();
        marquee_offset = 0;
    }
}

/// MotoNav's pill positions in the two cruise layouts.
static void pill_rect(uint8_t layout, bool warn, float *x, float *y, float *w, float *h)
{
    if (layout == 0) { *x = 148; *y = 390; *w = 170; *h = 34; return; }
    if (warn)        { *x = 113; *y = 42;  *w = 240; *h = 46; return; }
    *x = 138; *y = 46; *w = 190; *h = 38;
}

// One geometry source for both .draw_moving (skip what isn't in this retained region) and .moving_boxes (where to
// redraw it). Otherwise a small change to a card's bounds would silently make its text clip.
static void speed_rect(float *x0, float *y0, float *x1, float *y1)
{
    float cap = fig_text_cap_height(&FIG_TYPE_SPD80);
    if (cap < 70) cap = 70;
    float sw = fig_text_width(&FIG_TYPE_SPD80, "888");
    if (sw < 160) sw = 160;
    *x0 = 233 - sw / 2 - 5; *y0 = 150 - cap / 2 - 5;
    *x1 = 233 + sw / 2 + 5; *y1 = 150 + cap / 2 + 9;
}
static void camera_rect(uint8_t layout, float *x0, float *y0, float *x1, float *y1)
{
    float cx = layout == 0 ? 233 : 413, cy = layout == 0 ? 60 : 153;
    *x0 = cx - 30; *y0 = cy - 30; *x1 = cx + 30; *y1 = cy + 30;
}
static void journey_rect(uint8_t layout, float *x0, float *y0, float *x1, float *y1)
{
    if (layout == 0) { *x0 = 28;  *y0 = 201; *x1 = 132; *y1 = 265; }
    else             { *x0 = 143; *y0 = 409; *x1 = 323; *y1 = 445; }
}
/// Just the marquee's text, not the whole pill. The pill itself is in the still part (it only changes when a warning
/// appears), so its box must not drag the speed box into the same retained region: that merged 54k-px region was the
/// one slow region in the frame log. Insets keep the text box >24 px away from the speed box's top edge.
static void marquee_rect(uint8_t layout, bool warn, float *x0, float *y0, float *x1, float *y1)
{
    float x, y, w, h;
    pill_rect(layout, warn, &x, &y, &w, &h);
    *x0 = x + 2; *y0 = y + 6; *x1 = x + w - 2; *y1 = y + h - 8;
}
static bool box_visible(float x0, float y0, float x1, float y1)
{
    int cx0, cy0, cx1, cy1;
    if (!gfx_frame_clip_get(&cx0, &cy0, &cx1, &cy1)) return true;   // a whole frame
    return x1 > cx0 && x0 < cx1 && y1 > cy0 && y0 < cy1;
}

// ---------- the background, speed, signs and cards ----------

// The cruise background itself: the built-in image or the user upload (#BG), one row-wise memcpy per row.
static void draw_bg_image(const fig_xf_t *f, float a, const fig_cruise_now_t *n)
{
    uint8_t bg = n ? n->bg : FIG_CRUISE_BG_BUILTIN0;
    if (bg == FIG_CRUISE_BG_USER && (!n || !fig_cruise_user_bg_ready())) bg = FIG_CRUISE_BG_BUILTIN0;
    // The token also carries layout, upload state, camera-card presence and the weather version: those change what
    // the still layer draws, so the hash changes once and repaints the whole frame (clearing old card positions).
    int token = 300 + bg * 4 + (n ? n->layout : 0) + (fig_cruise_user_bg_ready() ? 2 : 0)
              + (n && n->has_cam && n->cam_limit > 0 ? 16 : 0)
              + (fig_weather_now() ? 32 + (int)(fig_weather_version() & 31) : 0);
    // Built-in backgrounds are pre-expanded to RGB888 at build time and the user upload was expanded at commit
    // (fig_userbg), so every identity draw here is a row-wise memcpy.
    if (bg == FIG_CRUISE_BG_USER) fig_image_draw_user(f, fig_userbg_pixels(), 0, 0, a, token);
    else if (bg == FIG_CRUISE_BG_BUILTIN1)
        fig_image_draw_rgb888(f, fig_image_cruise_bg1, 466, 466, 0, 0, a, token);
    else fig_image_draw_rgb888(f, fig_image_cruise_bg0, 466, 466, 0, 0, a, token);

    // TEMP DIAGNOSTIC: over-speed red ring disabled with the background. To restore it, re-add `glow_on` to the
    // declaration and its two assignments, then uncomment the line below.
    // if (glow_on) fig_image_draw_glow_rle(f, fig_image_cruise_glow, FIG_GLOW_SEGMENTS, 0, 0, a, 320);
}

static void draw_background(const fig_xf_t *f, float a, const fig_cruise_now_t *n)
{
    // PLAN-029: during a weather burst the scene replaces the cruise background outright - built-in image, user
    // upload (#BG) and glow are not drawn while it is opaque. The short fade-in/out blends over the normal
    // background instead of black, so the switch is a cross-fade; once the burst ends this draws the image again.
    if (fig_weather_fx_burst_on()) {
        if (fig_weather_fx_burst_env() < 0.996f) draw_bg_image(f, a, n);
        fig_weather_fx_burst_draw(f, a);
        return;
    }
    draw_bg_image(f, a, n);
}

static void draw_speed(const fig_xf_t *f, float a, const fig_cruise_now_t *n)
{
    const fig_theme_t *th = fig_theme();
    char s[8];
    if (!n || !n->have_speed || n->speed < 0) snprintf(s, sizeof s, "--");
    else snprintf(s, sizeof s, "%d", (int)n->speed);
    bool over = n && n->has_cam && n->cam_limit > 0 && n->speed > n->cam_limit;

    // The font is scaled by the screen transform, but the outline (1 px) and the right-down shadow (2 px) are
    // fixed panel pixels, as in CnText::cnNumberOutlined: fixed offsets, never scaled with the em size.
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_SPD80, f->k);
    fig_color_t body = over ? th->error : th->onSurface;
    fig_color_t edge = fig_color_mix(fig_color_dim(th->onSurface, 0.04f), th->primary, 0.08f);
    float x = FIG_X(f, 233) - fig_text_width(&st, s) / 2;
    float y = FIG_Y(f, 150) + fig_text_cap_height(&st) / 2;
    int nbytes = (int)strlen(s);

    fig_text_draw_n(&st, x + 2, y + 2, s, nbytes, edge, a);      // the right-down shadow
    static const int around[8][2] = {
        { -1, -1 }, { 0, -1 }, { 1, -1 },
        { -1,  0 },            { 1,  0 },
        { -1,  1 }, { 0,  1 }, { 1,  1 },
    };
    for (int i = 0; i < 8; i++)                                  // the 8-neighbour outline
        fig_text_draw_n(&st, x + around[i][0], y + around[i][1], s, nbytes, edge, a);
    fig_text_draw_n(&st, x, y, s, nbytes, body, a);              // the bright body last
}

static void draw_camera(const fig_xf_t *f, float a, const fig_cruise_now_t *n)
{
    if (!n || !n->has_cam || n->cam_limit <= 0) return;
    const fig_theme_t *th = fig_theme();
    float cx = n->layout == 0 ? 233 : 413, cy = n->layout == 0 ? 60 : 153;
    fig_color_t dark = fig_color_dim(th->onSurface, 0.08f);
    char b[8];
    snprintf(b, sizeof b, "%d", (int)n->cam_limit);
    fig_circle(f, cx, cy, 28, th->error, a);
    fig_circle(f, cx, cy, 24, th->onSurface, a);
    fig_text_mid(&FIG_TYPE_BODY_LARGE, b, f, cx, cy, dark, a);
}

static void draw_pill(const fig_xf_t *f, float a, const fig_cruise_now_t *n, bool warn)
{
    const fig_theme_t *th = fig_theme();
    float x, y, w, h;
    pill_rect(n->layout, warn, &x, &y, &w, &h);
    fig_color_t fill = warn ? (n->layout == 0 ? th->warningContainer : fig_color_dim(th->onSurface, 0.06f))
                            : th->primaryContainer;
    fig_rrect(f, x, y, w, h, FIG_RADIUS_FULL(h), fill, a * 0.92f);
}

static void draw_journey(const fig_xf_t *f, float a, const fig_cruise_now_t *n)
{
    const fig_theme_t *th = fig_theme();
    char b[40];
    if (n->layout == 0) {
        fig_rrect(f, 28, 201, 104, 64, FIG_RADIUS_S, th->primary, a * 0.55f);
        fig_rrect(f, 30, 203, 100, 60, FIG_RADIUS_S, th->primaryContainer, a * 0.85f);
        snprintf(b, sizeof b, "%.1fkm", n->dist_m / 1000.0f);
        fig_text_mid(&FIG_TYPE_BODY_SMALL, b, f, 80, 222, th->onPrimaryContainer, a);
        snprintf(b, sizeof b, "%umin", (int)(n->dur_s / 60));
        fig_text_mid(&FIG_TYPE_BODY_SMALL, b, f, 80, 246, th->onPrimaryContainer, a);
    } else {
        fig_rrect(f, 143, 409, 180, 36, FIG_RADIUS_FULL(36), th->primaryContainer, a * 0.85f);
        snprintf(b, sizeof b, "%.1fkm %umin", n->dist_m / 1000.0f, (int)(n->dur_s / 60));
        fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, b, f, 233, 427, th->onPrimaryContainer, a);
    }
}

static void draw_weather(const fig_xf_t *f, float a)
{
    const fig_weather_now_t *w = fig_weather_now();
    if (!w) return;                                            // PLAN-014: no #W frame, no card
    const fig_theme_t *th = fig_theme();
    fig_rrect(f, 380 + FIG_WEATHER_DX, 293, 80, 56, FIG_RADIUS_S, th->surfaceContainerHigh, a * 0.55f);
    int icon = fig_weather_icon(w->icon);
    if (icon == FIG_ICON_NONE) icon = FIG_ICON_PARTLY_CLOUDY_DAY;
    fig_icon(f, icon, 400 + FIG_WEATHER_DX, 321, FIG_ICON_SIZE_S, th->primary, a);
    char b[12];
    snprintf(b, sizeof b, "%d°", (int)w->temp);
    fig_text_mid(&FIG_TYPE_BODY_SMALL, b, f, 436 + FIG_WEATHER_DX, 321, th->onSurface, a);
}

static void main_draw(const fig_xf_t *f, float a)
{
    // The pill backgrounds only change when a warning appears/disappears, so they belong in the still part. The
    // scrolling text inside them is the moving part; keeping the two apart stops the OS merging the slow speed box
    // with a box that is redrawn every frame. A pill with no text is not drawn at all (续航: an empty capsule is a
    // still element the panel would otherwise keep lit for).
    const fig_cruise_now_t *n = fig_cruise_now();
    draw_background(f, a, n);
    if (n) {
        if (n->road[0]) draw_pill(f, a, n, false);
        if (n->warn[0]) draw_pill(f, a, n, true);
    }
    // Weather is a still element: it changes rarely, and the token above repaints it when it does. Keeping it out
    // of .draw_moving avoids a moving box that would merge with the speed/journey/camera cluster.
    if (fig_weather_now()) draw_weather(f, a);
}

// ---------- the values that change with the phone, their boxes, NO DATA ----------

static void draw_marquee(const fig_xf_t *f, float a, bool warn)
{
    if (!marquee_text[0]) return;
    const fig_theme_t *th = fig_theme();
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_CN_BODY_MEDIUM, f->k * FIG_MARQUEE_SCALE);
    fig_color_t ink = warn ? th->onWarningContainer : th->onPrimaryContainer;
    const fig_cruise_now_t *n = fig_cruise_now();
    if (!n) return;
    float x, y, w, h;
    pill_rect(n->layout, warn, &x, &y, &w, &h);

    float clip0 = FIG_X(f, x) + 1, clip1 = FIG_X(f, x + w) - 1;
    float pad = 8 * f->k;
    float tw = fig_text_width(&st, marquee_text);
    float baseline = FIG_Y(f, y) + (h * f->k - st.line) / 2 + fig_text_baseline(&st);
    float loop = tw + FIG_MARQUEE_GAP * f->k;
    float start;
    if (tw <= clip1 - clip0 - 2 * pad) {
        start = clip0 + (clip1 - clip0 - tw) / 2;
        fig_text_draw_n(&st, start, baseline, marquee_text, (int)strlen(marquee_text), ink, a);
        return;
    }
    start = clip0 + pad - marquee_offset * f->k;
    for (int copy = -1; copy <= 2; copy++) {
        float sx = start + copy * loop;
        if (sx >= clip1 || sx + tw <= clip0) continue;
        int skip = prefix_width(&st, marquee_text, (clip0 - sx) / f->k);
        float prefix = fig_text_width_n(&st, marquee_text, skip);
        int count = prefix_width(&st, marquee_text + skip, (clip1 - sx - prefix) / f->k);
        if (count <= 0) continue;
        fig_text_draw_n(&st, sx + prefix, baseline, marquee_text + skip, count, ink, a);
    }
}

static void main_draw_moving(const fig_xf_t *f, float a)
{
    if (no_data()) {
        const fig_theme_t *th = fig_theme();
        fig_rrect(f, 0, 0, 466, 466, 0, fig_color_dim(th->onSurface, 0.0f), a * 0.62f);
        //fig_text_mid(&FIG_TYPE_DISPLAY_MEDIUM, "NO DATA", f, 233, 233, th->error, a);
        return;
    }
    const fig_cruise_now_t *n = fig_cruise_now();
    if (!n) return;
    // These used to be in .draw, so each #v changed the frame hash and forced a whole-screen repaint. They are now
    // the screen's moving parts; .moving_boxes below gives each its own small redraw window. The OS calls this once
    // per region, so skip every value whose rectangle misses the current clip: clipping hides its pixels, but would
    // still pay for laying out and rasterising its text.
    float x0, y0, x1, y1;
    speed_rect(&x0, &y0, &x1, &y1);
    if (box_visible(x0, y0, x1, y1)) draw_speed(f, a, n);

    camera_rect(n->layout, &x0, &y0, &x1, &y1);
    if (box_visible(x0, y0, x1, y1)) draw_camera(f, a, n);

    journey_rect(n->layout, &x0, &y0, &x1, &y1);
    if (box_visible(x0, y0, x1, y1)) draw_journey(f, a, n);

    if (n->warn[0]) {
        marquee_rect(n->layout, true, &x0, &y0, &x1, &y1);
        if (box_visible(x0, y0, x1, y1)) draw_marquee(f, a, true);
    }
    else if (n->road[0]) {
        marquee_rect(n->layout, false, &x0, &y0, &x1, &y1);
        if (box_visible(x0, y0, x1, y1)) draw_marquee(f, a, false);
    }
}

static int add_box(int b[][4], int n, int max, float x0, float y0, float x1, float y1)
{
    if (n >= max) return n;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 466) x1 = 466;
    if (y1 > 466) y1 = 466;
    if (x0 >= x1 || y0 >= y1) return n;
    b[n][0] = (int)x0; b[n][1] = (int)y0; b[n][2] = (int)x1; b[n][3] = (int)y1;
    return n + 1;
}

/// The rectangles the OS may redraw. Only the scrolling text (not the whole pill) is here: a full pill box used to
/// merge with the speed box into one 54k-px region that was redrawn every frame. Cards that disappear are cleared by
/// the one full repaint the token in draw_background() forces when their presence changes.
static int main_moving_boxes(int b[][4], int max)
{
    const fig_cruise_now_t *n = fig_cruise_now();
    if (no_data()) return add_box(b, 0, max, 0, 0, 466, 466);
    if (!n) return 0;

    int nb = 0;
    float x0, y0, x1, y1;
    speed_rect(&x0, &y0, &x1, &y1);
    nb = add_box(b, nb, max, x0, y0, x1, y1);

    if (n->has_cam && n->cam_limit > 0) {
        camera_rect(n->layout, &x0, &y0, &x1, &y1);
        nb = add_box(b, nb, max, x0, y0, x1, y1);
    }

    journey_rect(n->layout, &x0, &y0, &x1, &y1);
    nb = add_box(b, nb, max, x0, y0, x1, y1);

    // Mirror draw_marquee's priority exactly (warn over road): layout 1 puts the two pills at different rects, so a
    // box list that declares the other one would leave the drawn text in an undeclared region (never repaints).
    if (n->warn[0]) {
        marquee_rect(n->layout, true, &x0, &y0, &x1, &y1);
        nb = add_box(b, nb, max, x0, y0, x1, y1);
    }
    else if (n->road[0]) {
        marquee_rect(n->layout, false, &x0, &y0, &x1, &y1);
        nb = add_box(b, nb, max, x0, y0, x1, y1);
    }
    return nb;
}

static void main_step(float dt)
{
    // PLAN-029: the weather background burst (once on entry, on a scene change, then every 30 min; nothing while the
    // page is not on top). A burst left running when the screen goes off simply expires unseen (drawing is skipped
    // while locked), so waking the screen does not replay it.
    fig_weather_fx_burst_step(dt, fig_nav_top() == &MAIN);
    const fig_cruise_now_t *n = fig_cruise_now();
    sync_marquee(n);

    if (exit_at && fig_now() - exit_at > 10 && fig_alert_up()) { exit_at = 0; fig_alert_close(); }
    if (!marquee_text[0]) return;
    fig_text_style_t st = fig_text_scaled(&FIG_TYPE_CN_BODY_MEDIUM, FIG_MARQUEE_SCALE);
    float loop = fig_text_width(&st, marquee_text) + FIG_MARQUEE_GAP;
    float pill = n && n->layout == 0 ? 170 : (marquee_warn ? 240 : 190);
    if (loop <= pill - 16) { marquee_offset = 0; return; }
    float travel = (float)(fig_now() - marquee_at) * FIG_MARQUEE_SPEED - FIG_MARQUEE_HOLD * FIG_MARQUEE_SPEED;
    if (travel <= 0) { marquee_offset = 0; return; }
    float cycle = loop + FIG_MARQUEE_TAIL * FIG_MARQUEE_SPEED;
    float phase = fmodf(travel, cycle);
    marquee_offset = phase > loop ? loop : phase;
}

static void main_enter(void)
{
    printf("@DBG cruise main_enter\n");
    marquee_at = fig_now();
    marquee_offset = 0;
    exit_at = 0;
}

// ---------- exit confirmation (top button, 10 s timeout, dismiss cancels) ----------

static void exit_yes(void *ctx)
{
    (void)ctx;
    const fig_cruise_now_t *n = fig_cruise_now();
    bool was_on = n && n->on;
    exit_at = 0;
    fig__cruise_exit();
    if (was_on) fig__cruise_notify_exit();
    fig_sfx(FIG_SFX_CLICK);
    fig_nav_back();
}

static void exit_no(void *ctx)
{
    (void)ctx;
    exit_at = 0;
}

static void open_exit(void)
{
    if (fig_alert_up()) return;
    exit_at = fig_now();
    fig_alert_open(&(fig_alert_t){
        .app = &CRUISE_APP, .icon = FIG_ICON_CLOSE,
        .title = "退出巡航？", .text = "返回表盘并通知手机。",
        .title_style = &FIG_TYPE_CN_TITLE_MEDIUM, .text_style = &FIG_TYPE_CN_BODY_MEDIUM,
        .on_confirm = exit_yes, .on_dismiss = exit_no, .on_swiped = exit_no,
    });
}

static bool main_top_press(void) { open_exit(); return true; }

static const fig_screen_t MAIN = {
    .name = "cruise", .app = &CRUISE_APP, .time = false,
    .enter = main_enter, .step = main_step, .draw = main_draw,
    .draw_moving = main_draw_moving, .moving_boxes = main_moving_boxes,
    .top_press = main_top_press,
};

// ---------- the tile and the app ----------

static void tile_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_cruise_now_t *n = fig_cruise_now();
    char b[16];
    if (n && n->have_speed && n->speed >= 0) snprintf(b, sizeof b, "%d", n->speed);
    else snprintf(b, sizeof b, "--");
    fig_text_mid(&FIG_TYPE_NUMERAL_LARGE, b, f, 233, 178, th->onSurface, a);
    if (n && n->road[0]) fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, n->road, f, 233, 252, th->onSurfaceVariant, a);
    else fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, "巡航", f, 233, 252, th->onSurfaceVariant, a);
}

static void tile_tap(float x, float y)
{
    (void)x; (void)y;
    fig_nav_open_from(0, 0, 0);                     // clear any pending icon-open animation
    fig_nav_jump(&MAIN);                            // enter the cruise screen without a transition
}

static const fig_tile_t TILE = { .draw = tile_draw, .tap = tile_tap };

static void on_open(void)
{
    printf("@DBG cruise on_open has=%d depth=%d\n", (int)fig_nav_has(&MAIN), fig_nav_depth());
    fig_nav_open_from(0, 0, 0);                     // clear any pending icon-open animation
    fig_nav_jump(&MAIN);                            // no push transition: enter directly
    printf("@DBG cruise on_open jumped depth=%d top=%s\n", fig_nav_depth(),
           fig_nav_top() && fig_nav_top()->name ? fig_nav_top()->name : "(null)");
}

const fig_app_t CRUISE_APP = {
    .id = "cruise", .name = "巡航", .icon = -1, .icon_image = &CRUISE_ICON,
    .seed = 0x2F6B4D,
    .on_open = on_open, .tile = &TILE,
};
