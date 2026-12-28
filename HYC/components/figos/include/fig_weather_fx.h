// PLAN-028: weather motion scenes for the Weather app (immersive page background) and the watch face (a short
// ambient burst in the rim). Seven scenes keyed by the BLE snapshot's wxIcon (fig_weather.h): clear 0, clear night
// 10, cloudy 1/11, rain 3, heavy rain 4, thunderstorm 5, snow 6; anything else has no scene. Every particle is a
// pure function of the scene, its index and the animation time (no per-particle state, no heap); rain/snow density
// follows the first hourly pop of #W. See PLAN-028 for the scene table, the budgets and the acceptance steps.
#pragma once
#include <stdbool.h>

#include "fig_nav.h"

enum {
    FIG_WFX_NONE = -1,
    FIG_WFX_SUNNY = 0,
    FIG_WFX_NIGHT,
    FIG_WFX_CLOUDY,
    FIG_WFX_RAIN,
    FIG_WFX_HEAVY,
    FIG_WFX_THUNDER,
    FIG_WFX_SNOW,
};

/// The scene for the current weather snapshot (#W), or FIG_WFX_NONE (no snapshot, or an icon without a scene).
int fig_weather_fx_scene(void);
/// Ink (primary text) and accent (icon, secondary marks) for drawing the page over the scene; white when none.
fig_color_t fig_weather_fx_ink(void);
fig_color_t fig_weather_fx_accent(void);

// ----- the Weather app's main screen: advance in .step, draw back before its UI and front after it -----
// PLAN-030: a play is capped at FIG_WFX_PAGE_SEC (60 s). page_step runs in the screen's .step with visible = this
// screen is the top page; entering the page (or a scene change while visible) starts a fresh play. At the cap the
// clock stops on the last frame: the frame hash stays the same, the frame loop skips it and the scene is frozen
// (a full-screen lightning flash is dropped on the frozen frame). The dial burst (6 s) and the cruise/navigate
// burst (30 s, PLAN-029) are already shorter than this cap.
#define FIG_WFX_PAGE_SEC 60.0f
void fig_weather_fx_page_step(float dt, bool visible);
void fig_weather_fx_page_back(const fig_xf_t *f, float a);
void fig_weather_fx_page_front(const fig_xf_t *f, float a);
/// True while the page's scene is frozen after its play reached the cap; false when playing or hidden.
bool fig_weather_fx_page_frozen(void);
/// Bench control (`weather page [<sec>]`, PLAN-030): read (animation time s, frozen, seconds to the freeze, cap s).
void fig_weather_fx_page_status(float *t, bool *frozen, float *rest, float *sec);
/// Change the cap for bench tests (clamped to 1..3600 s; default FIG_WFX_PAGE_SEC, not persisted).
void fig_weather_fx_page_set_sec(float sec);

// ----- the watch face: a ~6 s faint ambient burst in the rim -----
// dial_step runs in fig__face_step (visible: the face page is the live, settled face at rest); dial_draw runs in
// draw_face after the dial's own art and before its slots. Quantised to 15 fps so frames in between hash the same
// and the frame loop skips them; once the burst ends nothing is drawn and the face is static again.
void fig_weather_fx_dial_step(float dt, bool visible);
void fig_weather_fx_dial_draw(const fig_xf_t *f, float a);

/// The scene's darkest (bottom-band) background colour: cut-outs drawn over the scene (the navigate HUD's black
/// discs) use it instead of pure black; black when there is no scene.
fig_color_t fig_weather_fx_floor(void);

/// A still frame of the scene background for the home tile (same art as the page, frozen at a fixed time: no motion,
/// no front layer, stays hash-stable); nothing when there is no scene. Pair with ink()/accent() for the text.
void fig_weather_fx_tile_back(const fig_xf_t *f, float a);

// ----- cruise / navigate: a 30 s weather background burst (PLAN-029) -----
// burst_step runs in the screen's .step with visible = this screen is the live top page (on top, awake, and for
// navigate: guidance present and not stale). The first visible frame, a scene change while visible, and every
// FIG_WFX_BURST_EVERY seconds of rest while visible each play the scene for FIG_WFX_BURST_SEC seconds; leaving the
// page (or the scene disappearing) stops it at once. burst_draw paints the background layer only (no front
// particles, no full-screen lightning) at env alpha, so the page's own UI stays on top; once it ends nothing is
// drawn and the page's own background is back.
#define FIG_WFX_BURST_SEC   30.0f
#define FIG_WFX_BURST_EVERY 1800.0f
void fig_weather_fx_burst_step(float dt, bool visible);
bool fig_weather_fx_burst_on(void);
/// 0 … 1 fade envelope (0.6 s in, 1 s out); 0 when not bursting.
float fig_weather_fx_burst_env(void);
void fig_weather_fx_burst_draw(const fig_xf_t *f, float a);
/// Bench control for the console (`weather burst [now|<sec>]`): force a burst now, change the replay interval and
/// read the state (on, elapsed s, seconds to the next periodic burst, interval s).
void fig_weather_fx_burst_trigger(void);
void fig_weather_fx_burst_set_every(float sec);
void fig_weather_fx_burst_status(bool *on, float *t, float *rest, float *every);
