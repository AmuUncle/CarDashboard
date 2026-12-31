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
#include "fig_cross.h"                               // PLAN-040: 导航复位时一并撤下路口放大图
#include "fig_clock.h"                               // arrival: the wall clock + remaining seconds
#include "fig_os.h"
#include "settings.h"                                // nav.style：导航 HUD 样式的持久化（用户选择开机沿用）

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
static int s_nav_style = 1;             // 导航 HUD 样式：0 = MotoNav 大箭头页，1 = 极简新版，2 = 透视车道页（PLAN-034）
#define NAV_STYLE_DEF 1                 // 从未保存过时的默认样式
#define NAV_STYLE_KEY "nav.style"       // settings/NVS 键：用户上次选择的样式，fig__guidance_init 开机读回

// ---- 到达后的结束提示 ----
// 到达 "A" 是终止回调：in_nav 置 false，但设备端不立刻退出导航页，而是保持到达画面并显示「导航结束」
// 提示，默认 10 s 后由 navigate.c 的 main_step 请求关闭；期间收到新的非 A 转向帧（新导航）清除本状态
// 并继续导航；用户主动退出导航页（页面离开导航栈）由 navigate.c on_frame 复位快照。
// 到达后手机约 4 s 补发的清屏 "C" 由 fig_bt_gatt.c 据 fig_guidance_arrived() 识别并忽略，避免提前关页。
static bool s_arrived;
static double s_arrived_at;
static float s_arrive_wait = 10.0f;
#define ARRIVE_WAIT_DEF 10.0f
#define ARRIVE_WAIT_MIN 0.5f
#define ARRIVE_WAIT_MAX 120.0f

int fig__guidance_style(void) { return s_nav_style; }

/// 只改 RAM（预览用）：`guidance demo [0|1|2]` 与 `guidance lanetest` 临时切样式，不覆盖用户保存的选择。
static bool style_set_ram(int style)
{
    if (style < 0 || style > 2) return false;
    s_nav_style = style;
    return true;
}

/// 切换并持久化（用户点击导航页 / `navstyle` / `guidance style`）：合法则写 settings，下次开机沿用。
bool fig__guidance_set_style(int style)
{
    if (!style_set_ram(style)) return false;
    char v[4];
    snprintf(v, sizeof v, "%d", style);
    settings_set(NAV_STYLE_KEY, v);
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

// PLAN-038 demo 路况桶（96 桶，与 FIG_GUIDANCE_JAM_N 一致）：前段畅通，中段依次出现缓行（黄）/ 拥堵（红）/
// 严重拥堵（深红）各色段，一圈循环开头由 demo_tick 设置，用来在模拟器里查看进度条路况着色与游标推进。
#define DEMO_JAM "000000000000000000000000000000111111110022222222222000111111100000000003333333300022222222200000"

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

// `guidance lanetest`: 车道全码走查 —— 每隔 s_lanetest_sec 秒换一屏车道快照，一次覆盖高德全部车道码
// （0..14 / 16..21 / 23 / 255）、部分推荐（bg 给可行驶全集、fr 只给推荐子集）与 1~8 车道混排。
// 与 demo/arrows 一样是 fig_now() 的纯函数：读取快照时惰性推进，无定时器、无阻塞；style 2 在车道带
// 下方叠一行「序号/总数 用例名」，串口同时打 @LANE 行。正常导航不走这里，s_lanetest 为假时零影响。
typedef struct {
    const char *name;
    uint8_t n;
    uint8_t bg[8];
    uint8_t fr[8];
} lane_case_t;

static const lane_case_t LANE_CASES[] = {
    // ---- 单车道：高德全部车道码（推荐 = 背景码，整条车道绿底高亮）----
    { "0 直行",                 1, { 0 },   { 0 } },
    { "1 左转",                 1, { 1 },   { 1 } },
    { "2 直行左转",             1, { 2 },   { 2 } },
    { "3 右转",                 1, { 3 },   { 3 } },
    { "4 直行右转",             1, { 4 },   { 4 } },
    { "5 左掉头",               1, { 5 },   { 5 } },
    { "6 左右转",               1, { 6 },   { 6 } },
    { "7 直行左右转",           1, { 7 },   { 7 } },
    { "8 右掉头",               1, { 8 },   { 8 } },
    { "9 直行左掉头",           1, { 9 },   { 9 } },
    { "10 直行右掉头",          1, { 10 },  { 10 } },
    { "11 左转左掉头",          1, { 11 },  { 11 } },
    { "12 右转右掉头",          1, { 12 },  { 12 } },
    { "13 直行左变宽",          1, { 13 },  { 13 } },
    { "14 左转左掉头左变宽",    1, { 14 },  { 14 } },
    { "16 直行左转左掉头",      1, { 16 },  { 16 } },
    { "17 右转左掉头",          1, { 17 },  { 17 } },
    { "18 左转右转左掉头",      1, { 18 },  { 18 } },
    { "19 直行右转左掉头",      1, { 19 },  { 19 } },
    { "20 左转右掉头",          1, { 20 },  { 20 } },
    { "21 公交车道",            1, { 21 },  { 21 } },
    { "23 可变车道",            1, { 23 },  { 23 } },
    { "255 不可走",             1, { 255 }, { 255 } },
    // ---- 部分推荐：bg 是可行驶方向全集，fr 只是本次推荐的方向子集（绿箭头 / 灰箭头同框）----
    { "2/0 直行左转只推直行",     1, { 2 },  { 0 } },
    { "2/1 直行左转只推左转",     1, { 2 },  { 1 } },
    { "7/0 直行左右转只推直行",   1, { 7 },  { 0 } },
    { "11/1 左转左掉头只推左转",  1, { 11 }, { 1 } },
    { "16/0 直行左转左掉头只推直行", 1, { 16 }, { 0 } },
    { "17/3 右转左掉头只推右转",  1, { 17 }, { 3 } },
    { "20/1 左转右掉头只推左转",  1, { 20 }, { 1 } },
    { "14/1 左转左掉头只推左转变宽", 1, { 14 }, { 1 } },
    { "2/255 直行左转不推荐",     1, { 2 },  { 255 } },
    // ---- 多车道：空态、特殊车道、常见路口与 8 车道满槽 ----
    { "无车道空态",             0, { 0 },   { 0 } },
    { "3车道公交可变禁行",      3, { 21, 23, 255 }, { 21, 23, 255 } },
    { "4车道推荐直行",          4, { 1, 0, 4, 3 },  { 255, 0, 255, 255 } },
    { "5车道推荐直行",          5, { 5, 1, 0, 4, 3 }, { 255, 255, 0, 255, 255 } },
    { "6车道左侧变宽",          6, { 13, 0, 2, 0, 4, 3 }, { 255, 0, 255, 255, 0, 255 } },
    { "8车道推荐中间两条",      8, { 1, 0, 4, 3, 1, 0, 4, 3 }, { 255, 0, 255, 255, 255, 0, 255, 255 } },
    { "8车道特殊码混排",        8, { 13, 16, 7, 21, 23, 18, 20, 255 }, { 13, 0, 7, 21, 23, 18, 1, 255 } },
    { "8车道组合码全绿",        8, { 1, 2, 3, 4, 6, 7, 9, 10 }, { 1, 2, 3, 4, 6, 7, 9, 10 } },
};
#define NLANE_CASES ((int)(sizeof LANE_CASES / sizeof LANE_CASES[0]))
#define LANETEST_S 3.0f       // 默认每个用例停留秒数（guidance lanetest <秒> 可改）

static bool s_lanetest;
static double s_lanetest_t0;
static float s_lanetest_sec = LANETEST_S;
static int s_lanetest_idx = -1;
static char s_lanetest_label[64];
static void demo_tick(void);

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

// Advance the lane walk-through: one LANE_CASES entry per s_lanetest_sec, pure function of fig_now().
static void lanetest_tick(void)
{
    double now = fig_now();
    double t = now - s_lanetest_t0;
    if (t < 0) t = 0;
    int idx = (int)(t / s_lanetest_sec) % NLANE_CASES;
    const lane_case_t *cs = &LANE_CASES[idx];
    if (s_have && idx == s_lanetest_idx) { s_now.rx_at = now; return; }   // same case this frame: keep fresh
    s_lanetest_idx = idx;
    s_have = true;
    s_now.in_nav = true;
    s_now.lane_n = cs->n;
    for (int i = 0; i < cs->n; i++) { s_now.lane_bg[i] = cs->bg[i]; s_now.lane_fr[i] = cs->fr[i]; }
    s_now.light_dist = -1;
    s_now.lights_to_turn = -1;
    touch();
    snprintf(s_lanetest_label, sizeof s_lanetest_label, "%d/%d %s", idx + 1, NLANE_CASES, cs->name);
    printf("@LANE %s\n", s_lanetest_label);       // 走查进度同步打到串口 / 模拟器终端
}

// Start the lane walk-through: style 2 (the page that draws every lane code), a fixed SL maneuver so the
// big arrow and ring stay put, and the first case is applied on the next snapshot read.
static void lanetest_begin(float sec)
{
    s_demo = false; s_demo_step = -1;
    s_arrows = false; s_arrow_idx = -1;
    s_lanetest = true;
    s_arrived = false; s_arrived_at = 0;
    s_lanetest_sec = sec;
    s_lanetest_t0 = fig_now();
    s_lanetest_idx = -1;
    s_lanetest_label[0] = '\0';
    style_set_ram(2);                                // 预览用，不改用户保存的 nav.style
    fig__guidance_set_maneuver("SL", 300, NAN);
    fig__guidance_set_trip(4800, 620, 4, 9000);
    fig__guidance_set_light(-1);
    fig__guidance_set_lights_to_turn(-1);
    fig__guidance_set_reroute(false);
    fig__guidance_set_faster(-1);
    fig__guidance_set_gps(false);
    fig__cruise_set_road("建国门外大街");          // 仅空态用例 / 切回其它样式时可见，复用既有路名
    fig__app_request_open("navigate");
}

/// 走查进行中时返回当前用例标注（"序号/总数 用例名"），否则 NULL；style 2 据此在车道带下方画小字。
const char *fig__guidance_lanetest_name(void)
{
    demo_tick();
    return (s_lanetest && s_lanetest_idx >= 0) ? s_lanetest_label : NULL;
}

// Advance the nav-demo snapshot to where a session would be at fig_now(); idempotent within a frame, bumps
// s_version once when a value moves. The read getters call it each frame (a timer-free, non-blocking feed).
static void demo_tick(void)
{
    if (s_arrows) { arrows_tick(); return; }
    if (s_lanetest) { lanetest_tick(); return; }
    if (!s_demo) return;
    double now = fig_now();
    double t = now - s_demo_t0;
    if (t < 0) t = 0;
    double loop = NAV_STEP_S * NAV_NSTEPS;
    double tl = fmod(t, loop);
    int step = (int)(tl / NAV_STEP_S);
    if (step >= NAV_NSTEPS) step = NAV_NSTEPS - 1;
    const nav_step_t *st = &NAV_STEPS[step];
    bool first_step = (step != s_demo_step);                              // 该 step 的第一帧（含每圈开头）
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
    // PLAN-038：每圈开头（step 0 的首帧）重新设置演示路况桶；set_trip 首次改写总长会清桶，故放在其后。
    if (first_step && step == 0) fig__guidance_set_jam(DEMO_JAM);
}

bool fig_guidance_ready(void) { return s_have; }
const fig_guidance_t *fig_guidance_now(void) { demo_tick(); return s_have ? &s_now : NULL; }
uint32_t fig_guidance_version(void) { return s_version; }

bool fig_guidance_stale(void)
{
    demo_tick();
    if (!s_have) return false;
    if (s_arrived) return false;           // 到达后手机不再推送转向帧：静默是预期状态，不显示 NO DATA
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

bool fig_guidance_arrived(void) { return s_arrived; }

int fig_guidance_arrive_left(void)
{
    if (!s_arrived) return -1;
    double left = (double)s_arrive_wait - (fig_now() - s_arrived_at);
    if (left <= 0.0) return 0;
    int s = (int)ceil(left);
    return s;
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
    if (!strcmp(dir, "A")) {
        s_now.lane_n = 0;                              // lanes are gone at the destination
        if (!s_arrived) { s_arrived = true; s_arrived_at = fig_now(); }   // 重复的 A 帧不重置倒计时
    } else {
        s_arrived = false;                             // 新导航（非 A 转向帧）：取消结束提示与倒计时
        s_arrived_at = 0;
    }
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
    int total = total_m > 0 ? total_m : -1;
    if (total != s_now.total_m) s_now.jam_n = 0;     // PLAN-038：新路线（总长变了）旧路况桶作废，等手机重发 #U
    s_now.total_m = total;
    touch();
}

// PLAN-038：全程路况桶（#U）。手机把高德整条路线的路况按里程等分 FIG_GUIDANCE_JAM_N 桶下发；
// 进度条按桶位置着色（缓行/拥堵/严重拥堵），其它地方保持底轨色。设备端只存表，不做路况计算。
int fig_guidance_jam_at(float frac)
{
    if (!s_have || s_now.jam_n == 0) return -1;
    if (frac <= 0.0f) return s_now.jam[0];
    int i = (int)(frac * (float)s_now.jam_n);
    if (i >= s_now.jam_n) i = s_now.jam_n - 1;
    return s_now.jam[i];
}

void fig__guidance_set_jam(const char *hex)
{
    if (!hex || !hex[0]) {                             // 空帧：清除路况（重算 / 无路况）
        if (s_now.jam_n) { s_now.jam_n = 0; touch(); }
        return;
    }
    int n = 0;
    while (hex[n] && n <= FIG_GUIDANCE_JAM_N) {
        if (hex[n] < '0' || hex[n] > '3') return;      // 非法桶值：整帧丢弃，保留旧桶
        n++;
    }
    if (n != FIG_GUIDANCE_JAM_N) return;               // 长度必须恰好 96 桶，否则丢弃
    for (int i = 0; i < n; i++) s_now.jam[i] = (uint8_t)(hex[i] - '0');
    s_now.jam_n = (uint8_t)n;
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
    s_lanetest = false;                                   // and the lane walk-through
    s_lanetest_idx = -1;
    s_lanetest_label[0] = '\0';
    s_arrived = false;                                    // 结束提示与倒计时一并取消
    s_arrived_at = 0;
    fig__cross_clear();                                   // PLAN-040：会话结束/断连/解绑都经这里，放大图一并撤下
    s_version++;
}

// ---- the console: read-only dump, plus a simulator feed so the HUD can be driven without a Bluetooth link ----
//   guidance                                print the current snapshot
//   guidance demo [on|off] [0|1|2]          play a looping turn-by-turn session (opens the navigate app);
//                                           optional style 0 = MotoNav big-arrow page, 1 = minimal HUD;
//                                           also drives speed, speed limit and a periodically approaching camera
//                                           (into fig_cruise, the same path as #v/#k) so overspeed can be seen
//   guidance style [0|1|2]                  set or query the navigation HUD style (0 = MotoNav, 1 = minimal, 2 = lane3)
//   guidance arrows [off]                   cycle every maneuver glyph, road line = its direction word (calibration)
//   guidance lanetest [on|off|SECONDS]      cycle every lane case (all Amap codes, partial picks, 1..8 lanes);
//                                           opens style 2, label under the lane band + an @LANE line per case
//   guidance arrive [SECONDS]               query/set the post-arrival hint wait (default 10 s, 0.5..120); the hint
//                                           starts on an "A" maneuver frame (guidance inject A 0) and auto-closes the page
//   guidance inject <dir> <dist> [angle]    one maneuver frame (dir ∈ S/L/R/SL/SR/U/A), opens the app
//   guidance trip <remainM> <remainS> [lights] [totalM]   whole-route remaining (m, s, count) and route length (m)
//   guidance light <dist>                   metres to the next traffic light (negative clears)
//   guidance turnlights <count>             traffic lights before this turn, excluding the turn's own (negative clears)
//   guidance speed <kmh> [limit dist]       the arrow page's speed block (#v; with a limit and a distance the
//                                           speed camera sign too, #k) — both go through fig_cruise, as live frames do
//   guidance road <name>                    the next road name (into fig_cruise, the HUD reads it back)
//   guidance lanes <hexpairs>               "#j" body: (background, recommended) Amap codes per lane; bare clears
//   guidance jam [hex]                      "#U" body: 96 bucket chars '0'畅 '1'缓 '2'堵 '3'严 (PLAN-038); bare clears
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
        int st = -1;                                       // 可选样式：0 = MotoNav，1 = 极简新版，2 = 透视车道页
        sscanf(args, " %7s", m);
        if (!strcmp(m, "on") || !strcmp(m, "off") || !*m) sscanf(args, " %*s %d", &st);
        else if (!strcmp(m, "0") || !strcmp(m, "1") || !strcmp(m, "2")) st = m[0] - '0';
        else if (*m) { printf("@ERR guidance demo [on|off] [0|1|2]\n"); return; }
        if (st >= 0 && !style_set_ram(st)) { printf("@ERR guidance style 0|1|2\n"); return; }   // demo 预览不写 nav.style
        if (!strcmp(m, "off")) {
            s_demo = false; s_arrows = false; s_lanetest = false;
            fig__cruise_set_speed(-1); fig__cruise_set_cam(false, 0, 0);   // 停掉 demo 提供的车速/电子眼
            s_demo_speed = -1; s_demo_cam = false; s_demo_cam_limit = -1; s_demo_cam_dist = -1;
            printf("@OK guidance demo off (style %d)\n", fig__guidance_style());
        } else {
            s_demo = true; s_arrows = false; s_lanetest = false; s_demo_t0 = fig_now(); s_demo_step = -1;
            s_demo_speed = -1; s_demo_cam = false; s_demo_cam_limit = -1; s_demo_cam_dist = -1;
            s_arrived = false; s_arrived_at = 0;          // 预览不叠到达提示
            fig__app_request_open("navigate");
            printf("@OK guidance demo on (style %d)\n", fig__guidance_style());
        }
        return;
    }
    if (!strcmp(w, "style")) {
        char m[8] = "";
        sscanf(args, " %7s", m);
        if (*m) {
            if (strcmp(m, "0") && strcmp(m, "1") && strcmp(m, "2")) { printf("@ERR guidance style 0|1|2\n"); return; }
            fig__guidance_set_style(m[0] - '0');
        }
        printf("@OK guidance style %d\n", fig__guidance_style());
        return;
    }
    if (!strcmp(w, "arrows")) {
        char m[8] = "";
        sscanf(args, " %7s", m);
        if (!strcmp(m, "off")) { s_arrows = false; printf("@OK guidance arrows off\n"); }
        else { s_arrows = true; s_demo = false; s_lanetest = false; s_arrows_t0 = fig_now(); s_arrow_idx = -1;
               s_arrived = false; s_arrived_at = 0; fig__app_request_open("navigate");
               printf("@OK guidance arrows on (cycle S/L/R/SL/SR/U/A, %.1fs each)\n", ARROW_S); }
        return;
    }
    if (!strcmp(w, "lanetest")) {
        char m[12] = "";
        sscanf(args, " %11s", m);
        if (!strcmp(m, "off") || !strcmp(m, "stop")) {
            s_lanetest = false; s_lanetest_idx = -1; s_lanetest_label[0] = '\0';
            printf("@OK guidance lanetest off\n");
            return;
        }
        float sec = LANETEST_S;
        if (*m && strcmp(m, "on") && (sscanf(m, "%f", &sec) != 1 || sec < 0.2f || sec > 60.0f)) {
            printf("@ERR guidance lanetest [on|off|SECONDS 0.2..60]\n");
            return;
        }
        lanetest_begin(sec);
        printf("@OK guidance lanetest on (%d cases, %.1fs each, style 2)\n", NLANE_CASES, (double)sec);
        return;
    }
    if (!strcmp(w, "arrive")) {
        char m[16] = "";
        sscanf(args, " %15s", m);
        if (*m) {
            float sec = 0;
            if (sscanf(m, "%f", &sec) != 1 || sec < ARRIVE_WAIT_MIN || sec > ARRIVE_WAIT_MAX) {
                printf("@ERR guidance arrive [SECONDS 0.5..120]\n");
                return;
            }
            s_arrive_wait = sec;
        }
        printf("@OK guidance arrive wait=%.1fs arrived=%d left=%d\n",
               (double)s_arrive_wait, (int)s_arrived, fig_guidance_arrive_left());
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
        s_lanetest = false; s_lanetest_idx = -1; s_lanetest_label[0] = '\0';   // 手动指定车道即接管走查
        set_lanes_hex(*args ? args : NULL);
        touch();
        printf("@OK guidance lanes %d\n", (int)s_now.lane_n);
        return;
    }
    if (!strcmp(w, "jam")) {
        while (*args == ' ') args++;
        fig__guidance_set_jam(*args ? args : NULL);    // 非法长度/字符整帧丢弃（保留旧桶），打印当前桶数
        printf("@OK guidance jam %d\n", (int)s_now.jam_n);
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
    printf("@OK guidance%s%s in_nav=%d style=%d dir=%s dist=%d angle=%.0f remain=%d/%ds lights=%d light=%d turnlights=%d lanes=%d jam=%d hints=%d%d%d"
           " total=%d trip=%.2f stale=%d rx=%.1f ver=%u arrived=%d left=%d\n",
           s_demo ? " DEMO" : "", s_arrows ? " ARROWS" : "", fig__guidance_style(),
           (int)s_now.in_nav, s_now.dir, s_now.dist, isnan(s_now.angle) ? -999.0 : (double)s_now.angle,
           s_now.remain_m, s_now.remain_s, s_now.lights, s_now.light_dist, s_now.lights_to_turn, (int)s_now.lane_n,
           (int)s_now.jam_n,
           (int)(s_now.rerouting && fig_now() - s_now.reroute_at < 20.0),
           (int)(s_now.faster_at && fig_now() - s_now.faster_at < 30.0), (int)s_now.gps_weak,
           s_now.total_m, (double)fig_guidance_trip_frac(),
           (int)fig_guidance_stale(), fig_now() - s_now.rx_at, (unsigned)s_version,
           (int)s_arrived, fig_guidance_arrive_left());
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
    s_arrive_wait = ARRIVE_WAIT_DEF;
    s_arrived = false;
    s_arrived_at = 0;
    s_nav_style = NAV_STYLE_DEF;
    char sv[4] = "";
    if (settings_get(NAV_STYLE_KEY, sv, sizeof sv) && sv[0] >= '0' && sv[0] <= '2' && !sv[1]) s_nav_style = sv[0] - '0';
    fig_console_add("guidance", cmd_guidance);
}
