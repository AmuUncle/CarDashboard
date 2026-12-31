// PLAN-014: weather state. The phone pushes #W/#WX; this module keeps the last valid snapshot in RAM and exposes it
// to the Weather app and its tile. No network, no JSON, no image slots: HYC renders Chinese text with its own fonts.
#include "fig_weather.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "fig_clock.h"
#include "fig_face.h"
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
    fig_comp_changed("weather.now");   // PLAN-043: faces showing the slot ask again on the next frame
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

// PLAN-028: `weather set <icon 0..11> [temp] [pop]` fills a synthetic snapshot (the same structure a #W frame
// parses into) so the seven scenes can be stepped through on the bench without the phone; `weather clear` drops it
// again (the page returns to "waiting for Bluetooth"). No argument keeps the original read-only report.
static void cmd_weather_set(const char *rest)
{
    int icon = -1, temp = 22, pop = 60;
    int n = rest ? sscanf(rest, "%d %d %d", &icon, &temp, &pop) : 0;
    if (n < 1 || icon < 0 || icon > 11) {
        printf("@ERR weather set <icon 0..11> [temp] [pop]\n");
        return;
    }
    if (temp < -100 || temp > 70) temp = 22;
    if (pop < 0 || pop > 100) pop = 60;

    fig_weather_now_t now;
    memset(&now, 0, sizeof now);
    now.icon = (uint8_t)icon;
    now.temp = (int16_t)temp;
    now.hourly = true;
    now.count = FIG_WEATHER_HOURLY_MAX;
    struct tm tm;
    int hour = 12, minute = 30;
    if (fig__clock_now(&tm)) { hour = tm.tm_hour; minute = tm.tm_min; }
    snprintf(now.time, sizeof now.time, "%02d:%02d", hour, minute);
    for (int i = 0; i < now.count; i++) {
        now.hours[i].hour = (uint8_t)((hour + i + 1) % 24);
        now.hours[i].icon = (uint8_t)icon;
        now.hours[i].temp = (int16_t)(temp + (i & 1));
        now.hours[i].pop = (uint8_t)pop;
    }
    fig__weather_set_now(&now);
    printf("@OK weather set icon=%d temp=%d pop=%d ver=%" PRIu32 "\n", icon, temp, pop, s_version);
}

// PLAN-029: `weather burst` reports the cruise/navigate background burst and its next periodic replay;
// `weather burst now` starts one at once; `weather burst <sec>` changes the replay interval (bench only, >= 5 s).
static void cmd_weather_burst(const char *rest)
{
    if (rest && !strcmp(rest, "now")) fig_weather_fx_burst_trigger();
    else if (rest && rest[0]) {
        float sec = 0;
        if (sscanf(rest, "%f", &sec) == 1) fig_weather_fx_burst_set_every(sec);
        else printf("@ERR weather burst [now|<sec>]\n");
    }
    bool on = false;
    float t = 0, r = 0, every = 0;
    fig_weather_fx_burst_status(&on, &t, &r, &every);
    printf("@OK weather burst on=%d t=%.1f rest=%.1f every=%.0f scene=%d\n",
           (int)on, t, r, every, fig_weather_fx_scene());
}

// PLAN-030: `weather page` reports the Weather page's scene animation (time, frozen, seconds to the freeze, cap);
// `weather page <sec>` changes the cap for bench tests (1..3600 s, default 60 s, not persisted).
static void cmd_weather_page(const char *rest)
{
    if (rest && rest[0]) {
        float sec = 0;
        if (sscanf(rest, "%f", &sec) == 1) fig_weather_fx_page_set_sec(sec);
        else printf("@ERR weather page [<sec>]\n");
    }
    float t = 0, r = 0, sec = 0;
    bool frozen = false;
    fig_weather_fx_page_status(&t, &frozen, &r, &sec);
    printf("@OK weather page t=%.1f frozen=%d rest=%.1f max=%.0f scene=%d\n",
           t, (int)frozen, r, sec, fig_weather_fx_scene());
}

static void cmd_weather(const char *a, const char *rest)
{
    if (a && !strcmp(a, "set")) { cmd_weather_set(rest); return; }
    if (a && !strcmp(a, "burst")) { cmd_weather_burst(rest); return; }
    if (a && !strcmp(a, "page")) { cmd_weather_page(rest); return; }
    if (a && !strcmp(a, "clear")) {
        s_have_now = false;
        s_version++;
        printf("@OK weather clear\n");
        return;
    }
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
