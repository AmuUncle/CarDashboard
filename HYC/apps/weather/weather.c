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

// The hourly forecast as the mockup's pill (docs/mockups/weather-fx.html): a translucent dark capsule with a hairline
// highlight, up to three columns (现在 / next two hours), each a small dim label over a bold temperature, thin vertical
// dividers between them. One column is "现在" alone; two or three split the capsule evenly.
static void draw_hourly(const fig_xf_t *f, float a, const fig_weather_now_t *n, fig_color_t ink)
{
    const float px = 84.0f, py = 280.0f, pw = 298.0f, ph = 68.0f, pr = 34.0f;
    const int cols = 1 + (n->count > 0) + (n->count > 1);
    // The panel: a hairline ring in ink at low alpha, then the dark fill 1 px inside it (no stroke API, so the ring shows
    // only where the inner rect leaves it uncovered).
    fig_rrect(f, px, py, pw, ph, pr, ink, a * 0.16f);
    fig_rrect(f, px + 1.0f, py + 1.0f, pw - 2.0f, ph - 2.0f, pr - 1.0f, fig_hex(0x080C14), a * 0.34f);
    const float colw = pw / cols;
    for (int k = 1; k < cols; k++)
        fig_rrect(f, px + colw * k - 0.5f, py + 18.0f, 1.0f, ph - 36.0f, 0.5f, ink, a * 0.12f);
    const fig_text_style_t tv = fig_text_scaled(&FIG_TYPE_NUMERAL_SMALL_PROMINENT, 0.62f);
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
        fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, b, f, cx, py + 20.0f, ink, a * 0.78f);
        snprintf(b, sizeof b, "%d°", temp);
        fig_text_mid(&tv, b, f, cx, py + 46.0f, ink, a);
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

    // With a scene (PLAN-028): scene background behind the UI, front particles/lightning after it, scene ink and
    // accent for contrast, and no centred icon (the condition line takes its place). Without one (2/7/8/9 or an
    // unknown icon): the original layout and theme roles.
    const int fx = fig_weather_fx_scene();
    const bool scene = fx >= 0;
    if (scene) fig_weather_fx_page_back(f, a);
    const fig_color_t ink = scene ? fig_weather_fx_ink() : th->onSurface;
    const fig_color_t dim = scene ? fig_weather_fx_ink() : th->onSurfaceVariant;
    const fig_color_t accent = scene ? fig_weather_fx_accent() : th->primary;
    const float dimA = scene ? 0.68f : 1.0f;

    char b[40];

    if (scene) {
        snprintf(b, sizeof b, "更新 %s", n->time);
        fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, b, f, FIG_REF_C, 96, dim, a * dimA);
        snprintf(b, sizeof b, "%d°", (int)n->temp);
        fig_text_mid(&FIG_TYPE_NUMERAL_LARGE, b, f, FIG_REF_C, 172, ink, a);
        const char *cond = scene_name(fx);
        if (n->count > 0 && (fx == FIG_WFX_RAIN || fx == FIG_WFX_HEAVY || fx == FIG_WFX_THUNDER || fx == FIG_WFX_SNOW))
            snprintf(b, sizeof b, "%s · 降水 %d%%", cond, (int)n->hours[0].pop);
        else
            snprintf(b, sizeof b, "%s", cond);
        fig_text_mid(&FIG_TYPE_CN_TITLE_SMALL, b, f, FIG_REF_C, 232, ink, a);
        fig_divider(f, a, FIG_REF_C - 96, 258, 192);
    } else {
        fig_icon(f, wx_icon(n->icon), FIG_REF_C, 108, FIG_ICON_SIZE_XL, accent, a);
        snprintf(b, sizeof b, "%d°", (int)n->temp);
        fig_text_mid(&FIG_TYPE_NUMERAL_LARGE, b, f, FIG_REF_C, 178, ink, a);
        snprintf(b, sizeof b, "更新 %s", n->time);
        fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, b, f, FIG_REF_C, 238, dim, a * dimA);
        fig_divider(f, a, FIG_REF_C - 96, 260, 192);
    }

    // The next hours: the translucent pill (现在 · next two hours), the mockup's layout for the foot of the page.
    draw_hourly(f, a, n, ink);

    if (scene) fig_weather_fx_page_front(f, a);
}
static const fig_screen_t MAIN = { .name = "weather", .app = &WEATHER_APP, .step = main_step, .draw = main_draw };

// ===== the tile: icon + temperature; a tap opens the app =====

static void tile_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    const fig_weather_now_t *n = fig_weather_now();
    if (!n) {
        fig_icon(f, FIG_ICON_PARTLY_CLOUDY_DAY, FIG_REF_C, 104, 56, th->primary, a);
        fig_text_mid(&FIG_TYPE_CN_TITLE_SMALL, "等待蓝牙数据", f, FIG_REF_C, 242, th->onSurface, a);
        return;
    }
    // PLAN-028: match the app page's look — the scene art behind (a still frame: the tile has no .step of its own)
    // and the scene ink/accent over it; icons without a scene keep the theme roles.
    const bool scene = fig_weather_fx_scene() >= 0;
    if (scene) fig_weather_fx_tile_back(f, a);
    const fig_color_t ink = scene ? fig_weather_fx_ink() : th->onSurface;
    const fig_color_t dim = scene ? fig_weather_fx_ink() : th->onSurfaceVariant;
    const fig_color_t accent = scene ? fig_weather_fx_accent() : th->primary;
    char b[24];
    fig_icon(f, wx_icon(n->icon), FIG_REF_C, 104, 56, accent, a);
    snprintf(b, sizeof b, "%d°", (int)n->temp);
    fig_text_mid(&FIG_TYPE_NUMERAL_MEDIUM, b, f, FIG_REF_C, 180, ink, a);
    snprintf(b, sizeof b, "更新 %s", n->time);
    fig_text_mid(&FIG_TYPE_CN_BODY_EXTRA_SMALL, b, f, FIG_REF_C, 226, dim, a * (scene ? 0.68f : 1.0f));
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
    .on_open = on_open, .tile = &TILE,
};
