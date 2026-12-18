// PLAN-015: cruise state. The phone pushes #z/#v/#k/#CN/#CW/#JL/#LAYOUT/#BG; this module keeps the last valid
// snapshot in RAM and exposes it to the Cruise app. No network, no JSON, no image slots. Layout and background style
// are persisted with the system settings (global keys, as in MotoNav's motonav namespace); everything else is RAM only.
#include "fig_cruise.h"

#include "fig_features.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "fig_os.h"

#ifndef HOST
#include "fig_bt.h"                                     // the real NUS notify, firmware only
#else
// HOST has no bt/ sources (Makefile OS_SRCS): the cruise/userbg modules still compile and link with this stub.
int fig_bt_notify(const uint8_t *data, uint16_t len);
int fig_bt_notify(const uint8_t *data, uint16_t len) { (void)data; (void)len; return 0; }
uint32_t fig_bt_last_rx(void);
uint32_t fig_bt_last_rx(void) { return 0; }
#endif

static fig_cruise_now_t s_now;
static bool s_have;
static bool s_user_bg_ready;
static uint32_t s_version;

static void touch(void)
{
    s_now.rx_at = fig_now();
    s_version++;
}

bool fig_cruise_ready(void) { return s_have; }
const fig_cruise_now_t *fig_cruise_now(void) { return s_have ? &s_now : NULL; }
int16_t fig_cruise_speed(void) { return s_have ? s_now.speed : -1; }
bool fig_cruise_speed_valid(void) { return s_have && s_now.have_speed; }
uint32_t fig_cruise_version(void) { return s_version; }
bool fig_cruise_user_bg_ready(void)
{
#if FIG_FEATURE_USER_BG
    return s_user_bg_ready;
#else
    return false;
#endif
}
bool fig_cruise_stale(void)
{
    return s_have && s_now.have_speed && fig_now() - s_now.rx_at > FIG_CRUISE_STALE_S;
}

void fig__cruise_set_speed(int v)
{
    s_have = true;
    s_now.speed = (int16_t)(v < -1 ? -1 : (v > 999 ? 999 : v));
    s_now.have_speed = true;
    touch();
}

void fig__cruise_set_cam(bool present, int limit, int dist)
{
    s_have = true;
    s_now.has_cam = present;
    if (present) {
        s_now.cam_limit = (int16_t)(limit > 32767 ? 32767 : (limit < -32768 ? -32768 : limit));
        s_now.cam_dist = (int16_t)(dist > 32767 ? 32767 : (dist < -32768 ? -32768 : dist));
    }
    touch();
}

void fig__cruise_set_road(const char *text)
{
    s_have = true;
    snprintf(s_now.road, sizeof s_now.road, "%s", text ? text : "");
    touch();
}

void fig__cruise_set_warn(const char *text)
{
    s_have = true;
    snprintf(s_now.warn, sizeof s_now.warn, "%s", text ? text : "");
    touch();
}

void fig__cruise_set_journey(uint32_t dist_m, uint32_t dur_s)
{
    s_have = true;
    s_now.dist_m = dist_m > 100000000u ? 100000000u : dist_m;
    s_now.dur_s = dur_s > 1000000u ? 1000000u : dur_s;
    touch();
}

void fig__cruise_set_layout(uint8_t layout)
{
    s_have = true;
    if (layout > 1) return;
    s_now.layout = layout;
    char b[4];
    snprintf(b, sizeof b, "%u", (unsigned)layout);
    settings_set("cruiselayout", b);
    touch();
}

void fig__cruise_set_bg(uint8_t bg)
{
    s_have = true;
#if !FIG_FEATURE_USER_BG
    if (bg == FIG_CRUISE_BG_USER) bg = FIG_CRUISE_BG_BUILTIN0;
#endif
    if (bg >= FIG_CRUISE_BG_COUNT) return;
    s_now.bg = bg;
    char b[4];
    snprintf(b, sizeof b, "%u", (unsigned)bg);
    settings_set("cruisebg", b);
    touch();
}

void fig__cruise_enter(void)
{
    s_have = true;
    // MotoNav cruiseStart clears the previous journey, road and warning.
    s_now.on = true;
    s_now.dist_m = 0;
    s_now.dur_s = 0;
    s_now.road[0] = 0;
    s_now.warn[0] = 0;
    touch();
}

void fig__cruise_exit(void)
{
    s_have = true;
    s_now.on = false;
    touch();
}

void fig__cruise_notify_exit(void)
{
    fig_bt_notify((const uint8_t *)"T,CE", 4);
}

void fig__cruise_reset(void)
{
    memset(&s_now, 0, sizeof s_now);
    s_now.speed = -1;
    s_now.layout = 1;
    s_have = false;
    s_user_bg_ready = false;
    s_version++;
}

void fig__cruise_user_bg_ready_set(bool ready)
{
    s_user_bg_ready = ready;
    if (!ready && s_now.bg == FIG_CRUISE_BG_USER) s_now.bg = FIG_CRUISE_BG_BUILTIN0;
    touch();
}

// ---- the read-only console command ----
static void cmd_cruise(const char *a, const char *rest)
{
    (void)a; (void)rest;
    if (!s_have) {
        printf("@OK cruise no data\n");
        return;
    }
    const fig_cruise_now_t *n = &s_now;
    uint32_t last_rx = fig_bt_last_rx();                  // BLE age, to separate "phone stopped" from "parser dropped"
    double blerx = last_rx ? fig_now() - last_rx / 1000.0 : 0;
    if (blerx < 0) blerx = 0;
    printf("@OK cruise on=%d speed=%d cam=%d limit=%d dist=%d road=%s warn=%s m=%" PRIu32
           " s=%" PRIu32 " layout=%u bg=%u userbg=%d stale=%d rx=%.1f blerx=%.1f ver=%" PRIu32 "\n",
           (int)n->on, (int)n->speed, (int)n->has_cam, (int)n->cam_limit, (int)n->cam_dist,
           n->road, n->warn, n->dist_m, n->dur_s, (unsigned)n->layout, (unsigned)n->bg,
           (int)s_user_bg_ready, (int)fig_cruise_stale(), fig_now() - n->rx_at, blerx, s_version);
}

void fig__cruise_init(void)
{
    memset(&s_now, 0, sizeof s_now);
    s_now.speed = -1;
    s_now.layout = 1;                       // MotoNav default
    s_now.bg = FIG_CRUISE_BG_BUILTIN0;
    char v[8];
    if (settings_get("cruiselayout", v, sizeof v)) {
        int n = atoi(v);
        if (n == 0 || n == 1) s_now.layout = (uint8_t)n;
    }
    if (settings_get("cruisebg", v, sizeof v)) {
        int n = atoi(v);
        if (n >= 0 && n < FIG_CRUISE_BG_COUNT) s_now.bg = (uint8_t)n;
    }
#if !FIG_FEATURE_USER_BG
    if (s_now.bg == FIG_CRUISE_BG_USER) s_now.bg = FIG_CRUISE_BG_BUILTIN0;
#endif
    s_now.rx_at = fig_now();
    s_user_bg_ready = false;
    s_version = 0;
    fig_console_add("cruise", cmd_cruise);
}
