// Weather: an offline shell. Wi-Fi, HTTPS and the network client were removed in PLAN-012; weather data will arrive
// over Bluetooth in a later plan. Until then the app keeps its registration, icon, main screen and tile, and shows a
// Chinese placeholder. It makes no network calls and parses no JSON.
#include "weather.h"

// ===== the main screen: a placeholder until Bluetooth supplies data =====

static void main_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    fig_icon(f, FIG_ICON_PARTLY_CLOUDY_DAY, FIG_REF_C, 176, 88, th->primary, a);
    fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "等待蓝牙数据", f, FIG_REF_C, 248, th->onSurface, a);
    fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, "天气数据将通过蓝牙同步到此设备", f, FIG_REF_C, 292, th->onSurfaceVariant, a);
}
static const fig_screen_t MAIN = { .name = "weather", .app = &WEATHER_APP, .draw = main_draw };

// ===== the tile: the same placeholder; a tap opens the app =====

static void tile_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    fig_icon(f, FIG_ICON_PARTLY_CLOUDY_DAY, FIG_REF_C, 168, 64, th->primary, a);
    fig_text_mid(&FIG_TYPE_CN_TITLE_SMALL, "等待蓝牙数据", f, FIG_REF_C, 242, th->onSurface, a);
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
