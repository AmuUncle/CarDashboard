// PLAN-025 (阶段A): navigation guidance state. See fig_guidance.h. The phone pushes a bare "<dir>,<dist>[,<angle>]"
// maneuver frame, "#NA,<remainM>,<remainS>,<lights>" for the trip and "#g,<dist>" for the next light; this module
// keeps the last snapshot in RAM and exposes it to apps/navigate. No allocation, no blocking, no drawing. Layout is
// fixed (unlike cruise's two layouts); only the shared telemetry lives elsewhere (fig_cruise).
#include "fig_guidance.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fig_os.h"

static fig_guidance_t s_now;
static bool s_have;
static uint32_t s_version;

// The recognised maneuver codes (iOS NaviBridge.iconToDir). Anything else is not a maneuver frame.
static bool dir_known(const char *d)
{
    if (!strcmp(d, "S") || !strcmp(d, "L") || !strcmp(d, "R") ||
        !strcmp(d, "SL") || !strcmp(d, "SR") || !strcmp(d, "U") || !strcmp(d, "A"))
        return true;
    return false;
}

static void touch(void)
{
    s_now.rx_at = fig_now();
    s_version++;
}

bool fig_guidance_ready(void) { return s_have; }
const fig_guidance_t *fig_guidance_now(void) { return s_have ? &s_now : NULL; }
uint32_t fig_guidance_version(void) { return s_version; }

bool fig_guidance_stale(void)
{
    return s_have && fig_now() - s_now.rx_at > FIG_GUIDANCE_STALE_S;
}

bool fig_guidance_active(void)
{
    return s_have && s_now.in_nav && !fig_guidance_stale();
}

bool fig__guidance_set_maneuver(const char *dir, int dist, float angle)
{
    if (!dir || !dir_known(dir)) return false;         // not a maneuver frame: let the caller fall through
    s_have = true;
    snprintf(s_now.dir, sizeof s_now.dir, "%s", dir);
    s_now.dist = dist < 0 ? 0 : (dist > 999999 ? 999999 : dist);
    s_now.angle = angle;
    // "A" (arrive) is a terminal callback: the session is over, but the arrive icon still shows until it ages out.
    s_now.in_nav = strcmp(dir, "A") != 0;
    touch();
    return true;
}

void fig__guidance_set_trip(int remain_m, int remain_s, int lights)
{
    s_have = true;
    s_now.remain_m = remain_m < 0 ? 0 : remain_m;
    s_now.remain_s = remain_s < 0 ? 0 : remain_s;
    s_now.lights = lights < 0 ? 0 : (lights > 999 ? 999 : lights);
    touch();
}

void fig__guidance_set_light(int dist)
{
    s_have = true;
    s_now.light_dist = dist < 0 ? -1 : dist;
    touch();
}

void fig__guidance_reset(void)
{
    memset(&s_now, 0, sizeof s_now);
    s_now.angle = NAN;
    s_now.light_dist = -1;
    s_have = false;
    s_version++;
}

// ---- the read-only console command ----
static void cmd_guidance(const char *a, const char *rest)
{
    (void)a; (void)rest;
    if (!s_have) {
        printf("@OK guidance no data\n");
        return;
    }
    printf("@OK guidance in_nav=%d dir=%s dist=%d angle=%.0f remain=%d/%ds lights=%d light=%d stale=%d rx=%.1f ver=%u\n",
           (int)s_now.in_nav, s_now.dir, s_now.dist, isnan(s_now.angle) ? -999.0 : (double)s_now.angle,
           s_now.remain_m, s_now.remain_s, s_now.lights, s_now.light_dist,
           (int)fig_guidance_stale(), fig_now() - s_now.rx_at, (unsigned)s_version);
}

void fig__guidance_init(void)
{
    memset(&s_now, 0, sizeof s_now);
    s_now.angle = NAN;
    s_now.light_dist = -1;
    s_now.rx_at = fig_now();
    s_have = false;
    s_version = 0;
    fig_console_add("guidance", cmd_guidance);
}
