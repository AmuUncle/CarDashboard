// PLAN-025 (导航指引 HUD · 阶段A): the navigation guidance snapshot pushed by the MotoNav app over BLE. Pure RAM,
// mirrors fig_cruise: no network, no image slots, no PSRAM. The phone is the navigation engine (Amap on iOS); this
// module only holds what the round-screen HUD needs and does not draw. The BLE parser writes it; apps/navigate reads
// it. Shared telemetry (speed, camera/speed-limit, road name, warning) is NOT duplicated here — the HUD reads those
// from fig_cruise, which the same #v/#k/#CN/#CW frames already fill. What lives here is nav-only: the maneuver
// (direction code + distance + turn angle), the whole-route trip (remaining distance/time/lights) and the next
// traffic-light distance, plus whether a nav session is running.
//
// (The name is fig_guidance, not fig_nav: components/figos/include/fig_nav.h and sys/nav.h are figOS's own screen
// navigation stack — Wear-style page push/pop — and have nothing to do with map navigation.)
//
// Maneuver direction codes (NaviBridge.iconToDir / reference VectorDrawing.dirAngle): S straight, L left, R right,
// SL slight-left, SR slight-right, U u-turn, A arrive. A bare BLE frame "<dir>,<dist>[,<angle>]" carries them; angle
// (degrees, left negative) is optional and only present for L/R/SL/SR when the phone computed the junction angle.
//
// PLAN-025 (阶段B, 1:1 移植 MotoNav 大箭头页 NavigationPage.drawNavFrame): the snapshot also carries what the arrow
// page draws around the maneuver glyph — the lane lines (#j), the hint banners (#y rerouting / #h faster route /
// #x weak GPS) and the trip-ring progress (accumulated from the #NA remaining, MotoNav's progDone/progLastRm).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char  dir[4];         // maneuver code: S/L/R/SL/SR/U/A; empty until the first valid frame
    int   dist;           // metres to the next maneuver (#<dir>,<dist>)
    float angle;          // junction turn angle in degrees (left negative); NAN when the phone sent none
    int   remain_m;       // whole-route remaining distance, m (#NA)
    int   remain_s;       // whole-route remaining time, s (#NA)
    int   lights;         // remaining traffic lights (#NA)
    int   light_dist;     // metres to the next traffic light, m; -1 when none (#g)
    bool  in_nav;         // a nav session is running: set by a maneuver frame, cleared on arrive ("A") / reset
    double rx_at;         // fig_now() of the last nav frame (drives staleness)
    // lanes (#j): up to 8 lanes, each a pair of Amap direction codes (background / recommended). lane_n 0: none
    // shown; a recommended code of 0xF marks a lane that must not be highlighted (MotoNav laneBg/laneFr).
    uint8_t lane_n;
    uint8_t lane_bg[8];
    uint8_t lane_fr[8];
    // hints (MotoNav drawNavHints): rerouting banner (shown at most 20 s from the event, #y,1), faster-route banner
    // (30 s, #h,<min>; a bare #h clears it), weak-GPS mark (#x,1). *_at holds fig_now() of the event, 0 = none.
    bool   rerouting;
    double reroute_at;
    int    faster_min;
    double faster_at;
    bool   gps_weak;
    // trip ring (MotoNav progDone/progLastRm/progLastAt, fed by #NA remaining): metres counted as driven.
    long   prog_done;
    int    prog_last_rm;  // last received remaining metres; -1 = none yet
    double prog_last_at;
} fig_guidance_t;

/// A nav frame has arrived at least once (the snapshot is populated).
bool fig_guidance_ready(void);
const fig_guidance_t *fig_guidance_now(void);
/// True while a session is running and its last frame is fresh. The HUD uses this to pick guidance vs placeholder.
bool fig_guidance_active(void);
/// Bumps on every nav state change so a screen can drive its frame hash.
uint32_t fig_guidance_version(void);
/// The last nav frame is older than FIG_GUIDANCE_STALE_S seconds (data-interrupted placeholder).
#define FIG_GUIDANCE_STALE_S 6.0
bool fig_guidance_stale(void);
/// Trip-ring target: driven / (driven + remaining), 0…1; -1 when there is no meaningful progress yet (MotoNav
/// tripFrac: needs a received remaining, and a route of at least 300 m). Smoothed by the HUD, not here.
float fig_guidance_trip_frac(void);
/// "HH:MM" estimated arrival (wall clock + remain_s); false when either is unavailable.
bool fig_guidance_arrival(char *out, size_t n);

// OS-internal writers. The BLE parser is the only production caller.
void fig__guidance_init(void);
/// A bare "<dir>,<dist>[,<angle>]" maneuver frame. Sets in_nav true (arrive "A" ends the session), clamps dist.
/// Returns true when dir was a recognised code (so the parser can tell a maneuver frame from an unknown bare frame).
bool fig__guidance_set_maneuver(const char *dir, int dist, float angle);
/// "#NA,<remainM>,<remainS>,<lights>": whole-route remaining distance (m), time (s), traffic-light count.
void fig__guidance_set_trip(int remain_m, int remain_s, int lights);
/// "#g,<dist>": metres to the next traffic light; pass a negative dist to clear (no light ahead).
void fig__guidance_set_light(int dist);
/// "#j,<hex pairs>": n lanes (≤ 8) of (background, recommended) Amap codes; n 0 clears (a bare "#j").
void fig__guidance_set_lanes(const uint8_t *bg, const uint8_t *fr, int n);
/// "#y,0/1": rerouting banner. on stamps the event time (the HUD shows it at most 20 s) and clears a faster banner.
void fig__guidance_set_reroute(bool on);
/// "#h,<min>": faster-route banner with its minutes; a negative min clears it (a bare "#h").
void fig__guidance_set_faster(int minutes);
/// "#x,0/1": weak-GPS mark.
void fig__guidance_set_gps(bool weak);
/// Full reset (disconnect / UNPAIR): drops the snapshot and ends the session.
void fig__guidance_reset(void);
