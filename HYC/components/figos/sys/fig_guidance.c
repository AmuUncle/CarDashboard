// PLAN-025 (阶段A): navigation guidance state. See fig_guidance.h. The phone pushes a bare "<dir>,<dist>[,<angle>]"
// maneuver frame, "#NA,<remainM>,<remainS>,<lights>[,<totalM>]" for the trip and "#g,<dist>" for the next light;
// this module keeps the last snapshot in RAM and exposes it to apps/navigate. No allocation, no blocking, no drawing.
// Layout is fixed (unlike cruise's two layouts); only the shared telemetry lives elsewhere (fig_cruise). 阶段B adds what the
// 1:1 MotoNav arrow page needs around the glyph: lanes (#j), hint banners (#y/#h/#x) and the route total length
// carried by #NA (from AMapNaviRoute.routeLength; the phone computes trip progress, no device-side accumulation).
#include "fig_guidance.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fig_cruise.h"                              // demo: the HUD reads the next road name from cruise's #CN
#include "fig_clock.h"                               // arrival: the wall clock + remaining seconds
#include "fig_os.h"

#ifndef HOST
#include "fig_bt.h"                                  // fig_bt_last_rx: the link heartbeat the phone's P frames feed
#else
// HOST has no bt/ sources: fig_cruise.c provides the single shared stub fig_bt_last_rx() { return 0; }
// ("no link"), which leaves stale as a pure data-age test for the scenarios' `wait`-based NO DATA shot.
uint32_t fig_bt_last_rx(void);
#endif

static fig_guidance_t s_now;
static bool s_have;
static uint32_t s_version;
static int s_nav_style = 1;             // 导航 HUD 默认样式：0 = MotoNav 大箭头页，1 = 极简新版

int fig__guidance_style(void) { return s_nav_style; }

bool fig__guidance_set_style(int style)
{
    if (style != 0 && style != 1) return false;
    s_nav_style = style;
    return true;
}

// ---- simulator feed (no BLE): `guidance demo` plays a looping turn-by-turn session, `guidance inject/trip/…`
// sets one snapshot. The BLE entry fig_bt_handle_message needs a connected+authenticated link, which the simulator
// has none of, so the HUD is driven through the console instead (the same pattern as `imu inject` / `mic inject`).
// Demo values are a pure function of fig_now(), so the read getters can advance it lazily each frame with no timer,
// task or blocking — and repeated calls within one frame are idempotent (fig_now() is stable across a frame).
static bool s_demo;
static double s_demo_t0;
static int s_demo_step = -1;
// demo 驱动的车速/电子眼（写入 fig_cruise，和 #v/#k BLE 帧同一路径）；缓存上次值避免每帧触发刷新
static int  s_demo_speed = -1;
static bool s_demo_cam;
static int  s_demo_cam_limit = -1;
static int  s_demo_cam_dist = -1;

// `guidance arrows`: a calibration cycle that shows every maneuver glyph one after another, with the road line
// replaced by that direction's text, so each arrow shape can be matched to its label.
static bool s_arrows;
static double s_arrows_t0;
static int s_arrow_idx = -1;

typedef struct { const char *dir; int dist0; const char *road; const char *lanes; int limit; } nav_step_t;
static const nav_step_t NAV_STEPS[] = {
    // lanes: "#j" hex pairs (background, recommended) per lane, Amap codes 0 straight / 1 left / 3 right, f = not
    // recommended (iOS NaviBridge.onLanes encoding) — so the demo also exercises the lane row.
    // limit: 每段路的限速（电子眼限速牌与超速判定用它）。
    { "R",  850, "建国门外大街", "0f0f33", 60 },
    { "L",  620, "长安街",       "110f0f", 60 },
    { "SR", 400, "东三环中路",   NULL,     80 },
    { "S", 1200, "通惠河北路",   NULL,     70 },
    { "U",  150, "广渠门桥",     NULL,     40 },
};
#define NAV_NSTEPS ((int)(sizeof NAV_STEPS / sizeof NAV_STEPS[0]))
#define NAV_STEP_S 4.0        // each maneuver shows this long; its distance counts down across it

typedef struct { const char *dir; const char *label; } arrow_seq_t;
static const arrow_seq_t ARROW_SEQ[] = {
    { "S",  "直行" },
    { "L",  "左转" },
    { "R",  "右转" },
    { "SL", "左前方" },
    { "SR", "右前方" },
    { "U",  "掉头" },
    { "A",  "到达" },
};
#define NARROWS ((int)(sizeof ARROW_SEQ / sizeof ARROW_SEQ[0]))
#define ARROW_S 2.5           // each glyph holds this long before advancing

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

// one "#j" hex digit (MotoNav hexVal)
static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)(c | 0x20);
    return (c >= 'a' && c <= 'f') ? 10 + (c - 'a') : 0;
}

// apply a "#j" body (pairs of hex digits) to the snapshot; NULL/short → no lanes
static void set_lanes_hex(const char *s)
{
    int n = 0;
    while (s && s[2 * n] && s[2 * n + 1] && n < 8) n++;
    s_now.lane_n = (uint8_t)n;
    for (int i = 0; i < n; i++) { s_now.lane_bg[i] = (uint8_t)hexv(s[2 * i]); s_now.lane_fr[i] = (uint8_t)hexv(s[2 * i + 1]); }
}

// Cycle the calibration glyphs: one maneuver shape per ARROW_S, the road line showing that direction's word. Also a
// pure function of fig_now(), driven from the read getters each frame.
static void arrows_tick(void)
{
    double now = fig_now();
    double t = now - s_arrows_t0; if (t < 0) t = 0;
    int idx = (int)(t / ARROW_S) % NARROWS;
    const arrow_seq_t *s = &ARROW_SEQ[idx];
    if (idx != s_arrow_idx) { fig__cruise_set_road(s->label); s_arrow_idx = idx; }   // road line becomes the direction word
    if (s_have && !strcmp(s_now.dir, s->dir)) { s_now.rx_at = now; return; }          // same glyph this frame: keep fresh
    s_have = true;
    snprintf(s_now.dir, sizeof s_now.dir, "%s", s->dir);
    s_now.dist = (idx + 1) * 100;                // a distinct, readable number per arrow
    s_now.angle = NAN;
    s_now.remain_m = s_now.remain_s = s_now.lights = 0;   // no trip line: just arrow + number + label
    s_now.light_dist = -1;
    s_now.lights_to_turn = -1;
    s_now.lane_n = 0;                            // calibration shows the glyph alone (MotoNav iconFitAt region full)
    s_now.in_nav = true;                          // force active, even for "A", so the arrive mark previews too
    touch();
}

// Advance the nav-demo snapshot to where a session would be at fig_now(); idempotent within a frame, bumps
// s_version once when a value moves. The read getters call it each frame (a timer-free, non-blocking feed).
static void demo_tick(void)
{
    if (s_arrows) { arrows_tick(); return; }
    if (!s_demo) return;
    double now = fig_now();
    double t = now - s_demo_t0;
    if (t < 0) t = 0;
    double loop = NAV_STEP_S * NAV_NSTEPS;
    double tl = fmod(t, loop);
    int step = (int)(tl / NAV_STEP_S);
    if (step >= NAV_NSTEPS) step = NAV_NSTEPS - 1;
    const nav_step_t *st = &NAV_STEPS[step];
    float phase = (float)((tl - step * NAV_STEP_S) / NAV_STEP_S);        // 0..1 across the step
    int dist = (int)(st->dist0 * (1.0f - phase) + 0.5f);                  // counts down to the turn
    const int total_m = 8000;                                             // demo 的总里程，等同高德 routeLength
    int remain_m = total_m - (int)(tl * 420.0); if (remain_m < 200) remain_m = 200;
    int remain_s = 1500 - (int)(tl * 70.0);  if (remain_s < 30) remain_s = 30;
    int lights = 6 - (int)(tl / 2.2);        if (lights < 0) lights = 0;

    if (step != s_demo_step) {
        fig__cruise_set_road(st->road);
        set_lanes_hex(st->lanes);                 // lanes follow the maneuver, as with the real SDK feed
        s_now.lights_to_turn = 2 + (step % 3);    // demo value for the "#G" count (turn's own light excluded)
        s_demo_step = step;
    }

    // 限速 + 电子眼演示：每 8 s 出现一次 5 s 的接近电子眼过程（距离 350 m 递减到 0），
    // 车速在当前限速附近正弦波动（±6 km/h），于是会周期性地触发超速红带与红色车速。
    double cam_t = fmod(t, 8.0);
    bool has_cam = cam_t < 5.0;
    int cam_dist = has_cam ? (int)(350.0 * (1.0 - cam_t / 5.0)) : 0;
    int speed = st->limit + (int)(6.0 * sinf((float)t * 0.9f) + 0.5f);
    if (speed < 20) speed = 20;
    if (speed != s_demo_speed) { fig__cruise_set_speed(speed); s_demo_speed = speed; }
    if (has_cam != s_demo_cam || (has_cam && (st->limit != s_demo_cam_limit || cam_dist != s_demo_cam_dist))) {
        fig__cruise_set_cam(has_cam, st->limit, cam_dist);
        s_demo_cam = has_cam; s_demo_cam_limit = st->limit; s_demo_cam_dist = cam_dist;
    }

    if (s_have && !strcmp(s_now.dir, st->dir) && s_now.dist == dist &&
        s_now.remain_m == remain_m && s_now.remain_s == remain_s && s_now.lights == lights) {
        s_now.rx_at = now;                                                // same frame's numbers: keep it fresh, no repaint
        return;
    }
    s_have = true;
    snprintf(s_now.dir, sizeof s_now.dir, "%s", st->dir);
    s_now.dist = dist;
    s_now.angle = NAN;                                                    // let the HUD rotate the arrow from the dir code
    s_now.light_dist = -1;
    s_now.lights_to_turn = -1;
    s_now.in_nav = true;
    fig__guidance_set_trip(remain_m, remain_s, lights, total_m);  // 底部进度线与全程环直接用高德总里程计算
}

bool fig_guidance_ready(void) { return s_have; }
const fig_guidance_t *fig_guidance_now(void) { demo_tick(); return s_have ? &s_now : NULL; }
uint32_t fig_guidance_version(void) { return s_version; }

bool fig_guidance_stale(void)
{
    demo_tick();
    if (!s_have) return false;
    double now = fig_now();
    if (now - s_now.rx_at <= FIG_GUIDANCE_STALE_S) return false;
    // MotoNav's red ring means the data feed stopped. A still car is not that: Amap pushes the maneuver frame
    // when it changes, so a parked car can go over STALE_S with a healthy link, while the phone's `P` heartbeat
    // (fig_bt_last_rx_ms, updated on every enqueue) keeps flowing. Stale only when nav data AND the link are both
    // quiet; when the link drops for real the ring shows until frames resume or the session is reset.
    uint32_t last_rx = fig_bt_last_rx();
    double blerx = last_rx ? now - last_rx / 1000.0 : 1e9;
    return blerx > FIG_GUIDANCE_STALE_S;
}

bool fig_guidance_active(void)
{
    return s_have && s_now.in_nav && !fig_guidance_stale();
}

// 全程进度由手机侧高德 routeLength 与 routeRemainDistance 决定，设备端只做一次减法，不累加。
float fig_guidance_trip_frac(void)
{
    if (!s_have || !s_now.in_nav || s_now.total_m < 300) return -1.0f;
    float p = (float)(s_now.total_m - s_now.remain_m) / (float)s_now.total_m;
    return p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p);
}

bool fig_guidance_arrival(char *out, size_t n)
{
    if (!s_have || s_now.remain_s <= 0 || !out || n < 6) return false;
    struct tm t;
    if (!fig__clock_now(&t)) return false;
    t.tm_sec += s_now.remain_s;                   // MotoNav bottom line: arrive at HH:MM (phone-time based)
    mktime(&t);                                   // normalises the fields (and would apply DST if the zone had one)
    fig__clock_hm(&t, out, n, false);
    return true;
}

bool fig__guidance_set_maneuver(const char *dir, int dist, float angle)
{
    if (!dir || !dir_known(dir)) return false;         // not a maneuver frame: let the caller fall through
    // MotoNav CommandReceiver: a fresh nav started after an arrive recounts the trip ring from zero.
    if (!strcmp(dir, "A")) { s_now.lane_n = 0; }       // lanes are gone at the destination
    s_have = true;
    snprintf(s_now.dir, sizeof s_now.dir, "%s", dir);
    s_now.dist = dist < 0 ? 0 : (dist > 999999 ? 999999 : dist);
    s_now.angle = angle;
    // "A" (arrive) is a terminal callback: the session is over, but the arrive icon still shows until it ages out.
    s_now.in_nav = strcmp(dir, "A") != 0;
    touch();
    return true;
}

void fig__guidance_set_trip(int remain_m, int remain_s, int lights, int total_m)
{
    s_have = true;
    s_now.remain_m = remain_m < 0 ? 0 : remain_m;
    s_now.remain_s = remain_s < 0 ? 0 : remain_s;
    s_now.lights = lights < 0 ? 0 : (lights > 999 ? 999 : lights);
    s_now.total_m = total_m > 0 ? total_m : -1;
    touch();
}

void fig__guidance_set_light(int dist)
{
    s_have = true;
    s_now.light_dist = dist < 0 ? -1 : dist;
    touch();
}

void fig__guidance_set_lights_to_turn(int count)
{
    s_have = true;
    s_now.lights_to_turn = count < 0 ? -1 : (count > 99 ? 99 : count);
    touch();
}

void fig__guidance_set_lanes(const uint8_t *bg, const uint8_t *fr, int n)
{
    if (n < 0) n = 0;
    if (n > 8) n = 8;
    s_have = true;
    s_now.lane_n = (uint8_t)n;
    for (int i = 0; i < n; i++) { s_now.lane_bg[i] = bg[i]; s_now.lane_fr[i] = fr[i]; }
    touch();
}

void fig__guidance_set_reroute(bool on)
{
    s_have = true;
    s_now.rerouting = on;
    s_now.reroute_at = on ? fig_now() : 0;
    if (on) { s_now.faster_min = 0; s_now.faster_at = 0; }     // MotoNav: rerouting supersedes a faster-route tip
    touch();
}

void fig__guidance_set_faster(int minutes)
{
    s_have = true;
    if (minutes < 0) { s_now.faster_min = 0; s_now.faster_at = 0; }
    else { s_now.faster_min = minutes; s_now.faster_at = fig_now(); }
    touch();
}

void fig__guidance_set_gps(bool weak)
{
    s_have = true;
    s_now.gps_weak = weak;
    touch();
}

void fig__guidance_reset(void)
{
    memset(&s_now, 0, sizeof s_now);
    s_now.angle = NAN;
    s_now.light_dist = -1;
    s_now.lights_to_turn = -1;
    s_now.total_m = -1;
    s_have = false;
    s_demo = false;                                       // a pairing change stops the simulated session too
    s_demo_step = -1;
    s_demo_speed = -1; s_demo_cam = false; s_demo_cam_limit = -1; s_demo_cam_dist = -1;
    s_arrows = false;                                     // and the calibration cycle
    s_arrow_idx = -1;
    s_version++;
}

// ---- the console: read-only dump, plus a simulator feed so the HUD can be driven without a Bluetooth link ----
//   guidance                                print the current snapshot
//   guidance demo [on|off] [0|1]            play a looping turn-by-turn session (opens the navigate app);
//                                           optional style 0 = MotoNav big-arrow page, 1 = minimal HUD;
//                                           also drives speed, speed limit and a periodically approaching camera
//                                           (into fig_cruise, the same path as #v/#k) so overspeed can be seen
//   guidance style [0|1]                    set or query the navigation HUD style (0 = MotoNav, 1 = minimal)
//   guidance arrows [off]                   cycle every maneuver glyph, road line = its direction word (calibration)
//   guidance inject <dir> <dist> [angle]    one maneuver frame (dir ∈ S/L/R/SL/SR/U/A), opens the app
//   guidance trip <remainM> <remainS> [lights] [totalM]   whole-route remaining (m, s, count) and route length (m)
//   guidance light <dist>                   metres to the next traffic light (negative clears)
//   guidance turnlights <count>             traffic lights before this turn, excluding the turn's own (negative clears)
//   guidance speed <kmh> [limit dist]       the arrow page's speed block (#v; with a limit and a distance the
//                                           speed camera sign too, #k) — both go through fig_cruise, as live frames do
//   guidance road <name>                    the next road name (into fig_cruise, the HUD reads it back)
//   guidance lanes <hexpairs>               "#j" body: (background, recommended) Amap codes per lane; bare clears
//   guidance hint reroute|faster [min]|gps|off   the banner states a live session would show (#y/#h/#x)
//   guidance clear                          stop the demo and drop the snapshot
static void cmd_guidance(const char *a, const char *rest)
{
    // the board's console splits off the first word; the host harness hands the whole line: read either the same way
    char line[96], w[16] = "";
    snprintf(line, sizeof line, "%s %s", a ? a : "", rest ? rest : "");
    int used = 0;
    sscanf(line, " %15s %n", w, &used);
    const char *args = line + used;

    if (!strcmp(w, "demo")) {
        char m[8] = "";
        int st = -1;                                       // 可选样式：0 = MotoNav，1 = 极简新版
        sscanf(args, " %7s", m);
        if (!strcmp(m, "on") || !strcmp(m, "off") || !*m) sscanf(args, " %*s %d", &st);
        else if (!strcmp(m, "0") || !strcmp(m, "1")) st = m[0] - '0';
        else if (*m) { printf("@ERR guidance demo [on|off] [0|1]\n"); return; }
        if (st >= 0 && !fig__guidance_set_style(st)) { printf("@ERR guidance style 0|1\n"); return; }
        if (!strcmp(m, "off")) {
            s_demo = false; s_arrows = false;
            fig__cruise_set_speed(-1); fig__cruise_set_cam(false, 0, 0);   // 停掉 demo 提供的车速/电子眼
            s_demo_speed = -1; s_demo_cam = false; s_demo_cam_limit = -1; s_demo_cam_dist = -1;
            printf("@OK guidance demo off (style %d)\n", fig__guidance_style());
        } else {
            s_demo = true; s_arrows = false; s_demo_t0 = fig_now(); s_demo_step = -1;
            s_demo_speed = -1; s_demo_cam = false; s_demo_cam_limit = -1; s_demo_cam_dist = -1;
            fig__app_request_open("navigate");
            printf("@OK guidance demo on (style %d)\n", fig__guidance_style());
        }
        return;
    }
    if (!strcmp(w, "style")) {
        char m[8] = "";
        sscanf(args, " %7s", m);
        if (*m) {
            if (strcmp(m, "0") && strcmp(m, "1")) { printf("@ERR guidance style 0|1\n"); return; }
            fig__guidance_set_style(m[0] - '0');
        }
        printf("@OK guidance style %d\n", fig__guidance_style());
        return;
    }
    if (!strcmp(w, "arrows")) {
        char m[8] = "";
        sscanf(args, " %7s", m);
        if (!strcmp(m, "off")) { s_arrows = false; printf("@OK guidance arrows off\n"); }
        else { s_arrows = true; s_demo = false; s_arrows_t0 = fig_now(); s_arrow_idx = -1; fig__app_request_open("navigate");
               printf("@OK guidance arrows on (cycle S/L/R/SL/SR/U/A, %.1fs each)\n", ARROW_S); }
        return;
    }
    if (!strcmp(w, "inject")) {
        char dir[4] = ""; int dist = 0; float ang = NAN;
        int got = sscanf(args, " %3[^ ] %d %f", dir, &dist, &ang);
        if (got < 2 || !fig__guidance_set_maneuver(dir, dist, ang)) { printf("@ERR guidance inject <dir> <dist> [angle]\n"); return; }
        fig__app_request_open("navigate");
        printf("@OK guidance inject %s %dm\n", dir, dist);
        return;
    }
    if (!strcmp(w, "trip")) {
        int rm = 0, rs = 0, lt = 0, tm = -1;
        if (sscanf(args, " %d %d %d %d", &rm, &rs, &lt, &tm) < 2) { printf("@ERR guidance trip <remainM> <remainS> [lights] [totalM]\n"); return; }
        fig__guidance_set_trip(rm, rs, lt, tm);
        printf("@OK guidance trip %dm %ds %d lights total=%dm\n", rm, rs, lt, tm);
        return;
    }
    if (!strcmp(w, "light")) {
        int d = 0;
        if (sscanf(args, " %d", &d) != 1) { printf("@ERR guidance light <dist>\n"); return; }
        fig__guidance_set_light(d);
        printf("@OK guidance light %dm\n", d);
        return;
    }
    if (!strcmp(w, "turnlights")) {
        int n = -1;
        if (sscanf(args, " %d", &n) != 1) { printf("@ERR guidance turnlights <count>\n"); return; }
        fig__guidance_set_lights_to_turn(n);
        printf("@OK guidance turnlights %d\n", s_now.lights_to_turn);
        return;
    }
    if (!strcmp(w, "speed")) {
        int v = 0, limit = 0, dist = 0;
        int got = sscanf(args, " %d %d %d", &v, &limit, &dist);
        if (got < 1) { printf("@ERR guidance speed <kmh> [limit dist]\n"); return; }
        fig__cruise_set_speed(v < -1 ? -1 : (v > 999 ? 999 : v));      // the same writers the #v/#k BLE frames use
        if (got >= 3) fig__cruise_set_cam(true, limit, dist);
        else fig__cruise_set_cam(false, 0, 0);
        printf("@OK guidance speed %d\n", v);
        return;
    }
    if (!strcmp(w, "road")) {
        while (*args == ' ') args++;
        if (!*args) { printf("@ERR guidance road <name>\n"); return; }
        fig__cruise_set_road(args);
        printf("@OK guidance road %s\n", args);
        return;
    }
    if (!strcmp(w, "lanes")) {
        while (*args == ' ') args++;
        set_lanes_hex(*args ? args : NULL);
        touch();
        printf("@OK guidance lanes %d\n", (int)s_now.lane_n);
        return;
    }
    if (!strcmp(w, "hint")) {
        char m[12] = "";
        int min = 0;
        int got = sscanf(args, " %11s %d", m, &min);
        if (got < 1) { printf("@ERR guidance hint reroute|faster [min]|gps|off\n"); return; }
        if (!strcmp(m, "reroute")) fig__guidance_set_reroute(true);
        else if (!strcmp(m, "faster")) fig__guidance_set_faster(min > 0 ? min : 5);
        else if (!strcmp(m, "gps")) fig__guidance_set_gps(true);
        else if (!strcmp(m, "off")) { fig__guidance_set_reroute(false); fig__guidance_set_faster(-1); fig__guidance_set_gps(false); }
        else { printf("@ERR guidance hint reroute|faster [min]|gps|off\n"); return; }
        printf("@OK guidance hint %s\n", m);
        return;
    }
    if (!strcmp(w, "clear")) { s_demo = false; fig__guidance_reset(); printf("@OK guidance cleared\n"); return; }

    if (!s_have) { printf("@OK guidance no data\n"); return; }
    printf("@OK guidance%s%s in_nav=%d style=%d dir=%s dist=%d angle=%.0f remain=%d/%ds lights=%d light=%d turnlights=%d lanes=%d hints=%d%d%d"
           " total=%d trip=%.2f stale=%d rx=%.1f ver=%u\n",
           s_demo ? " DEMO" : "", s_arrows ? " ARROWS" : "", fig__guidance_style(),
           (int)s_now.in_nav, s_now.dir, s_now.dist, isnan(s_now.angle) ? -999.0 : (double)s_now.angle,
           s_now.remain_m, s_now.remain_s, s_now.lights, s_now.light_dist, s_now.lights_to_turn, (int)s_now.lane_n,
           (int)(s_now.rerouting && fig_now() - s_now.reroute_at < 20.0),
           (int)(s_now.faster_at && fig_now() - s_now.faster_at < 30.0), (int)s_now.gps_weak,
           s_now.total_m, (double)fig_guidance_trip_frac(),
           (int)fig_guidance_stale(), fig_now() - s_now.rx_at, (unsigned)s_version);
}

void fig__guidance_init(void)
{
    memset(&s_now, 0, sizeof s_now);
    s_now.angle = NAN;
    s_now.light_dist = -1;
    s_now.lights_to_turn = -1;
    s_now.total_m = -1;
    s_now.rx_at = fig_now();
    s_have = false;
    s_version = 0;
    s_demo = false;
    s_demo_step = -1;
    s_arrows = false;
    s_arrow_idx = -1;
    fig_console_add("guidance", cmd_guidance);
}
