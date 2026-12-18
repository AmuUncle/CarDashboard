// PLAN-015: the cruise snapshot pushed by the MotoNav app over BLE (#z/#v/#k/#CN/#CW/#JL/#LAYOUT/#BG). RAM only:
// a restart clears it and the next authenticated push fills it again. The Cruise app reads this; the BLE command
// parser (and the bulk image receiver) write it. No network, no JSON: HYC renders Chinese text with its own fonts.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define FIG_CRUISE_ROAD_MAX 196
#define FIG_CRUISE_WARN_MAX 64

// Background style: 0/1 built-in raw images, 2 the user-uploaded image in assets_0 (decision 2).
enum { FIG_CRUISE_BG_BUILTIN0 = 0, FIG_CRUISE_BG_BUILTIN1 = 1, FIG_CRUISE_BG_USER = 2, FIG_CRUISE_BG_COUNT = 3 };

typedef struct {
    int16_t speed;                          // km/h; -1: no valid speed
    bool has_cam;                           // #k with a speed camera
    int16_t cam_limit;                      // speed limit, km/h
    int16_t cam_dist;                       // distance to camera, m
    char road[FIG_CRUISE_ROAD_MAX];         // UTF-8 road name, NUL-terminated
    char warn[FIG_CRUISE_WARN_MAX];         // UTF-8 warning, NUL-terminated
    uint32_t dist_m;                        // #JL distance, m
    uint32_t dur_s;                         // #JL duration, s (also drives the red-ring blink)
    uint8_t layout;                         // 0 classic / 1 new (default 1)
    uint8_t bg;                             // FIG_CRUISE_BG_*
    bool on;                                // cruiseOn: #z,1 entered, #z,0 / exit clears
    bool have_speed;                        // at least one #v arrived (for NO DATA / placeholder)
    double rx_at;                           // fig_now() of the last cruise data frame
} fig_cruise_now_t;

/// Whether a cruise session is active (#z,1). The app may still read the snapshot when off.
bool fig_cruise_ready(void);
const fig_cruise_now_t *fig_cruise_now(void);
/// The single global vehicle-speed snapshot used by every MotoNav dial. -1: no valid #v has arrived.
int16_t fig_cruise_speed(void);
/// Whether at least one valid #v has arrived. Use with fig_cruise_stale() before showing a speed.
bool fig_cruise_speed_valid(void);
/// Bumps whenever any cruise state changes.
uint32_t fig_cruise_version(void);
/// Whether the user-uploaded background in assets_0 is valid and ready to draw.
bool fig_cruise_user_bg_ready(void);

/// True when the last cruise frame is older than FIG_CRUISE_STALE_S seconds (NO DATA overlay).
#define FIG_CRUISE_STALE_S 6.0
bool fig_cruise_stale(void);

// OS-internal writers. The BLE parser / bulk receiver are the only production callers.
void fig__cruise_init(void);
void fig__cruise_set_speed(int v);
void fig__cruise_set_cam(bool present, int limit, int dist);
void fig__cruise_set_road(const char *s);
void fig__cruise_set_warn(const char *s);
void fig__cruise_set_journey(uint32_t dist_m, uint32_t dur_s);
void fig__cruise_set_layout(uint8_t layout);
void fig__cruise_set_bg(uint8_t bg);
void fig__cruise_enter(void);
/// Exit, but keep the snapshot (matches MotoNav cruiseExit clearing state, not the UI data).
void fig__cruise_exit(void);
/// Notify the phone of a board-side exit (`T,CE`) after the user confirms.
void fig__cruise_notify_exit(void);
/// Full reset (on disconnect/UNPAIR): drops the whole snapshot.
void fig__cruise_reset(void);
/// Called by the bulk receiver after a successful user-background commit.
void fig__cruise_user_bg_ready_set(bool ready);
