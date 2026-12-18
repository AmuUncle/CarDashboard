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

    char b[24];

    // Current: icon, temperature (Latin numerals carry °), update time (CN role carries digits and ':').
    fig_icon(f, wx_icon(n->icon), FIG_REF_C, 108, FIG_ICON_SIZE_XL, th->primary, a);
    snprintf(b, sizeof b, "%d°", (int)n->temp);
    fig_text_mid(&FIG_TYPE_NUMERAL_LARGE, b, f, FIG_REF_C, 178, th->onSurface, a);
    snprintf(b, sizeof b, "更新 %s", n->time);
    fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, b, f, FIG_REF_C, 238, th->onSurfaceVariant, a);

    fig_divider(f, a, FIG_REF_C - 96, 260, 192);

    // The next six hours: hour · icon · temperature, one compact row each.
    for (int i = 0; i < n->count && i < FIG_WEATHER_HOURLY_MAX; i++) {
        const fig_weather_hour_t *h = &n->hours[i];
        float y = 282 + i * 24;
        snprintf(b, sizeof b, "%d时", (int)h->hour);
        fig_text_mid(&FIG_TYPE_CN_BODY_EXTRA_SMALL, b, f, FIG_REF_C - 80, y, th->onSurfaceVariant, a);
        fig_icon(f, wx_icon(h->icon), FIG_REF_C - 6, y, 24, th->primary, a);
        snprintf(b, sizeof b, "%d°", (int)h->temp);
        fig_text_mid(&FIG_TYPE_BODY_SMALL, b, f, FIG_REF_C + 72, y, th->onSurface, a);
    }
}
static const fig_screen_t MAIN = { .name = "weather", .app = &WEATHER_APP, .draw = main_draw };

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
    char b[24];
    fig_icon(f, wx_icon(n->icon), FIG_REF_C, 104, 56, th->primary, a);
    snprintf(b, sizeof b, "%d°", (int)n->temp);
    fig_text_mid(&FIG_TYPE_NUMERAL_MEDIUM, b, f, FIG_REF_C, 180, th->onSurface, a);
    snprintf(b, sizeof b, "更新 %s", n->time);
    fig_text_mid(&FIG_TYPE_CN_BODY_EXTRA_SMALL, b, f, FIG_REF_C, 226, th->onSurfaceVariant, a);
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
