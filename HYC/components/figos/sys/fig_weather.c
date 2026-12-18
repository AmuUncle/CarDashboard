// PLAN-014: weather state. The phone pushes #W/#WX; this module keeps the last valid snapshot in RAM and exposes it
// to the Weather app and its tile. No network, no JSON, no image slots: HYC renders Chinese text with its own fonts.
#include "fig_weather.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "fig_icons.h"
#include "fig_os.h"

static fig_weather_now_t s_now;
static fig_weather_extra_t s_extra;
static bool s_have_now;
static bool s_have_extra;
static uint32_t s_version;

// MotoNav wxIcon 0…11 -> the closest HYC Material icon. No sand/hail icon exists; fog is the fallback for dust,
// light rain for sleet. See PLAN-014 §2.2.
static const uint8_t WX_ICON_MAP[12] = {
    FIG_ICON_SUNNY,               // 0 晴
    FIG_ICON_PARTLY_CLOUDY_DAY,   // 1 多云
    FIG_ICON_CLOUD,               // 2 阴
    FIG_ICON_RAINY,               // 3 雨
    FIG_ICON_RAINY,               // 4 大雨
    FIG_ICON_THUNDERSTORM,        // 5 雷雨
    FIG_ICON_SNOWY,               // 6 雪
    FIG_ICON_FOGGY,               // 7 雾霾
    FIG_ICON_RAINY_LIGHT,         // 8 雨夹雪
    FIG_ICON_FOGGY,               // 9 沙尘（无专用图标，借用雾）
    FIG_ICON_CLEAR_NIGHT,         // 10 夜晴
    FIG_ICON_PARTLY_CLOUDY_NIGHT  // 11 夜多云
};

int fig_weather_icon(int wx_icon)
{
    return (wx_icon >= 0 && wx_icon < 12) ? (int)WX_ICON_MAP[wx_icon] : FIG_ICON_NONE;
}

bool fig_weather_ready(void) { return s_have_now; }
const fig_weather_now_t *fig_weather_now(void) { return s_have_now ? &s_now : NULL; }
bool fig_weather_extra_ready(void) { return s_have_extra; }
const fig_weather_extra_t *fig_weather_extra(void) { return s_have_extra ? &s_extra : NULL; }
uint32_t fig_weather_version(void) { return s_version; }

void fig__weather_set_now(const fig_weather_now_t *now)
{
    if (!now) return;
    s_now = *now;
    s_have_now = true;
    s_version++;
}

void fig__weather_set_extra(const fig_weather_extra_t *extra)
{
    if (!extra) return;
    s_extra = *extra;
    s_have_extra = true;
    s_version++;
}

void fig__weather_reset_extra(void)
{
    memset(&s_extra, 0, sizeof s_extra);
    s_extra.aqi = -1;
    s_extra.alerts = -1;
    s_have_extra = false;
    s_version++;
}

static void cmd_weather(const char *a, const char *rest)
{
    (void)a; (void)rest;
    if (!s_have_now) {
        printf("@OK weather no data\n");
        return;
    }
    const fig_weather_now_t *n = &s_now;
    const fig_weather_extra_t *e = s_have_extra ? &s_extra : NULL;
    printf("@OK weather icon=%u temp=%d time=%s hourly=%d count=%u aqi=%d alerts=%d level=%u rain=%u ver=%" PRIu32 "\n",
           (unsigned)n->icon, (int)n->temp, n->time, (int)n->hourly, (unsigned)n->count,
           e ? (int)e->aqi : -1, e ? (int)e->alerts : -1, e ? (unsigned)e->level : 0u,
           e ? (unsigned)e->rain_n : 0u, s_version);
}

void fig__weather_init(void)
{
    fig__weather_reset_extra();
    s_version = 0;
    fig_console_add("weather", cmd_weather);
}
