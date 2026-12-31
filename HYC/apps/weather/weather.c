// Weather: shows the MotoNav BLE weather snapshot pushed by the phone (#W/#WX, PLAN-014). Wi-Fi/HTTPS/JSON were
// removed in PLAN-012; the data now arrives over the NUS link (PLAN-013). Until a frame is pushed the app keeps its
// Chinese placeholder. #WX (AQI / alerts / minute-rain) is parsed and readable via the `weather` command but v1 only
// draws the #W current conditions and the next six hours — the Chinese subset lacks some glyphs and the round screen
// has no room for a summary. No network calls, no JSON, no persistence.
#include "weather.h"

#include <stdio.h>

#include "fig_weather.h"

// A MotoNav wxIcon mapped through fig_weather_icon(); fall back to a neutral cloud for an unknown icon.
static int wx_icon(int id)
{
    int icon = fig_weather_icon(id);
    return icon == FIG_ICON_NONE ? FIG_ICON_PARTLY_CLOUDY_DAY : icon;
}

// ===== complications (PLAN-043) =====
// weather.now: the temperature and the condition icon of the #W snapshot. Until the phone pushes a frame (RAM-only:
// a restart clears it) get() returns false, so the slot shows NO_DATA: the dim icon and "--". The provider has no
// on_tap, so a tap opens the Weather app through fig_app_t.on_open, grown out of the slot.
static bool now_get(fig_comp_type_t type, fig_comp_data_t *d)
{
    d->icon = FIG_ICON_PARTLY_CLOUDY_DAY;        // the placeholder when no #W has arrived
    const fig_weather_now_t *n = fig_weather_now();
    if (!n) return false;
    snprintf(d->text, sizeof d->text, "%d°", (int)n->temp);
    d->icon = wx_icon(n->icon);
    d->text_style = &FIG_TYPE_BODY_SMALL;        // "°" is in the Latin role, not in the CJK subset
    snprintf(d->desc, sizeof d->desc, "天气 %d°", (int)n->temp);
    (void)type;
    return true;
}
static const fig_comp_provider_t WEATHER_NOW = { .id = "weather.now", .name = "Temperature",
    .types = FIG_COMP_T(FIG_COMP_SHORT_TEXT), .get = now_get };
static const fig_comp_provider_t *const WEATHER_COMPS[] = { &WEATHER_NOW, NULL };

// ===== the main screen: current conditions + the next six hours =====

static const fig_screen_t MAIN;         // defined at the end of the screen; main_step asks whether it is on top

// PLAN-028: the condition name of the seven weather scenes (the page's immersive layout replaces the centred icon
// with this line; the scene itself carries the sun, moon, rain or snow).
static const char *scene_name(int fx)
{
    switch (fx) {
    case FIG_WFX_SUNNY: return "晴";
    case FIG_WFX_NIGHT: return "夜晴";
    case FIG_WFX_CLOUDY: return "多云";
    case FIG_WFX_RAIN: return "雨";
    case FIG_WFX_HEAVY: return "大雨";
    case FIG_WFX_THUNDER: return "雷雨";
    case FIG_WFX_SNOW: return "雪";
    default: return "";
    }
}

// Tier 1 of both the app page and the tile: condition + precipitation (rain/snow) or update time. Icons without a
// scene keep a small icon beside the text, centred as a group with the measured text width.
static void draw_cond_line(const fig_xf_t *f, float a, const fig_weather_now_t *n, int fx,
                           fig_color_t dim, fig_color_t accent, float dimA, float y)
{
    char b[40];
    if (fx >= 0) {
        const char *cond = scene_name(fx);
        if (n->count > 0 && (fx == FIG_WFX_RAIN || fx == FIG_WFX_HEAVY || fx == FIG_WFX_THUNDER || fx == FIG_WFX_SNOW))
            snprintf(b, sizeof b, "%s · 降水 %d%%", cond, (int)n->hours[0].pop);
        else
            snprintf(b, sizeof b, "%s · 更新 %s", cond, n->time);
        fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, b, f, FIG_REF_C, y, dim, a * dimA);
    } else {
        snprintf(b, sizeof b, "更新 %s", n->time);
        const fig_text_layer_t *tl = fig_text_layer(&FIG_TYPE_CN_BODY_SMALL, b, 0, 1, FIG_TEXT_LEFT);
        float tw = tl ? tl->box_w : 0;
        float x0 = FIG_REF_C - (28.0f + 8.0f + tw) / 2;
        fig_icon(f, wx_icon(n->icon), x0 + 14.0f, y, 28, accent, a);
        if (tl) fig_layer(tl, f, x0 + 36.0f, y - tl->box_h / 2, dim, a * dimA);
    }
}

// The hourly forecast as the mockup's pill (docs/mockups/weather-fx.html): a translucent dark capsule with a hairline
// highlight, up to three columns (现在 / next two hours), each a small dim label over a bold temperature, thin vertical
// dividers between them. One column is "现在" alone; two or three split the capsule evenly.
static void draw_hourly(const fig_xf_t *f, float a, const fig_weather_now_t *n, fig_color_t ink, bool compact)
{
    const float px = compact ? 72.0f : 84.0f, py = compact ? 276.0f : 280.0f;
    const float pw = compact ? 322.0f : 298.0f, ph = compact ? 62.0f : 68.0f, pr = ph * 0.5f;
    const float dy = compact ? 16.0f : 18.0f;
    const int cols = 1 + (n->count > 0) + (n->count > 1);
    // The panel: a hairline ring in ink at low alpha, then the dark fill 1 px inside it (no stroke API, so the ring shows
    // only where the inner rect leaves it uncovered).
    fig_rrect(f, px, py, pw, ph, pr, ink, a * 0.16f);
    fig_rrect(f, px + 1.0f, py + 1.0f, pw - 2.0f, ph - 2.0f, pr - 1.0f, fig_hex(0x080C14), a * 0.34f);
    const float colw = pw / cols;
    for (int k = 1; k < cols; k++)
        fig_rrect(f, px + colw * k - 0.5f, py + dy, 1.0f, ph - 2.0f * dy, 0.5f, ink, a * 0.12f);
    const fig_text_style_t lb = compact ? fig_text_scaled(&FIG_TYPE_CN_BODY_EXTRA_SMALL, 0.95f)
                                        : FIG_TYPE_CN_BODY_SMALL;
    const fig_text_style_t tv = fig_text_scaled(&FIG_TYPE_NUMERAL_SMALL_PROMINENT, compact ? 0.52f : 0.62f);
    const float ly = py + (compact ? 16.0f : 20.0f), vy = py + (compact ? 44.0f : 46.0f);
    for (int i = 0; i < cols; i++) {
        const float cx = px + colw * (i + 0.5f);
        char b[16];
        int temp;
        if (i == 0) {
            snprintf(b, sizeof b, "现在");
            temp = n->temp;
        } else {
            const fig_weather_hour_t *h = &n->hours[i - 1];
            snprintf(b, sizeof b, "%d时", (int)h->hour);
            temp = h->temp;
        }
        fig_text_mid(&lb, b, f, cx, ly, ink, a * 0.78f);
        snprintf(b, sizeof b, "%d°", temp);
        fig_text_mid(&tv, b, f, cx, vy, ink, a);
    }
}

static void main_step(float dt) { fig_weather_fx_page_step(dt, fig_nav_top() == &MAIN); }

static void main_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_weather_now_t *n = fig_weather_now();

    if (!n) {
        fig_icon(f, FIG_ICON_PARTLY_CLOUDY_DAY, FIG_REF_C, 120, FIG_ICON_SIZE_XL, th->primary, a);
        fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待蓝牙数据", f, FIG_REF_C, 248, th->onSurface, a);
        fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, "天气数据将通过蓝牙同步到此设备", f, FIG_REF_C, 292, th->onSurfaceVariant, a);
        return;
    }

    // The app page and the home tile share the same three-tier layout: condition (y138), big temperature (y212) and
    // the hourly pill at the foot. The app keeps the larger pill (24/37 px) and front particles/lightning; the tile
    // uses the compact pill to fit its y110..340 slot. Icons without a scene keep the theme roles.
    const int fx = fig_weather_fx_scene();
    const bool scene = fx >= 0;
    if (scene) fig_weather_fx_page_back(f, a);
    const fig_color_t ink = scene ? fig_weather_fx_ink() : th->onSurface;
    const fig_color_t dim = scene ? fig_weather_fx_ink() : th->onSurfaceVariant;
    const fig_color_t accent = scene ? fig_weather_fx_accent() : th->primary;
    const float dimA = scene ? 0.78f : 1.0f;

    draw_cond_line(f, a, n, fx, dim, accent, dimA, 138.0f);
    char b[40];
    snprintf(b, sizeof b, "%d°", (int)n->temp);
    fig_text_mid(&FIG_TYPE_NUMERAL_LARGE, b, f, FIG_REF_C, 212.0f, ink, a);
    draw_hourly(f, a, n, ink, false);

    if (scene) fig_weather_fx_page_front(f, a);
}
static const fig_screen_t MAIN = { .name = "weather", .app = &WEATHER_APP, .step = main_step, .draw = main_draw };

// ===== the tile: three balanced tiers inside the y110..340 content slot (condition, temperature, hourly pill) =====

static void tile_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_weather_now_t *n = fig_weather_now();
    if (!n) {
        fig_icon(f, FIG_ICON_PARTLY_CLOUDY_DAY, FIG_REF_C, 180, 56, th->primary, a);
        fig_text_mid(&FIG_TYPE_CN_TITLE_SMALL, "等待蓝牙数据", f, FIG_REF_C, 270, th->onSurface, a);
        return;
    }
    // Match the app page's look: the still scene art behind (the tile has no .step of its own) and the scene ink
    // over it; icons without a scene keep the theme roles. The title slot already carries the app icon, so no
    // second weather icon here — the content spreads over the whole slot instead of bunching at the top.
    const int fx = fig_weather_fx_scene();
    const bool scene = fx >= 0;
    if (scene) fig_weather_fx_tile_back(f, a);
    const fig_color_t ink = scene ? fig_weather_fx_ink() : th->onSurface;
    const fig_color_t dim = scene ? fig_weather_fx_ink() : th->onSurfaceVariant;
    const fig_color_t accent = scene ? fig_weather_fx_accent() : th->primary;
    char b[40];
    draw_cond_line(f, a, n, fx, dim, accent, scene ? 0.78f : 1.0f, 138.0f);
    snprintf(b, sizeof b, "%d°", (int)n->temp);
    fig_text_mid(&FIG_TYPE_NUMERAL_LARGE, b, f, FIG_REF_C, 212.0f, ink, a);
    draw_hourly(f, a, n, ink, true);
}
static void tile_tap(float x, float y) { (void)x; (void)y; fig_nav_open_from(FIG_REF_C, FIG_REF_C, 120); fig_nav_push(&MAIN, FIG_ENTER_PUSH); }
static const fig_tile_t TILE = { .draw = tile_draw, .tap = tile_tap };

// ===== the app =====

static void on_open(void)
{
    if (fig_nav_has(&MAIN)) fig_nav_jump(NULL);
    fig_nav_push(&MAIN, FIG_ENTER_PUSH);
}

extern const fig_app_icon_t WEATHER_ICON;      // weather_icon.c (tools/gen-app-icons.py, design/round-shell/icons/weather.svg)
const fig_app_t WEATHER_APP = { .icon_image = &WEATHER_ICON,
    .id = "weather", .name = "天气", .icon = FIG_ICON_PARTLY_CLOUDY_DAY, .seed = 0x9BC2E5,
    .on_open = on_open, .tile = &TILE, .complications = WEATHER_COMPS,
};
