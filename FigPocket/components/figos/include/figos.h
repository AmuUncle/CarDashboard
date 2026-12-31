// FigPocket: a pocket game console OS for the ESP32-S3 AMOLED board, built on figOS's toolkit and motion
// (Material 3 Expressive). Apps register here and get the OS's services and its UI toolkit.
//
// A product built on figOS has a main of its own that registers its apps as well: this project's is main/main.c.
//
// An app: fig_app_t below, registered from main before fig_run(). Its screens (fig_screen_t, nav.h) are pushed onto the
// one stack; nav draws them through a transform, so every transition is the OS's.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "fig_err.h"
#include "fig_gfx.h"
#include "fig_theme.h"
#include "fig_text.h"
#include "fig_curved_text.h"
#include "fig_icons.h"
#include "fig_nav.h"
#include "fig_spring.h"
#include "fig_audio.h"
#include "fig_app_icon.h"
#include "fig_widgets.h"
#include "fig_loading.h"
#include "fig_pill.h"
#include "fig_circular.h"
#include "fig_list.h"
#include "fig_dialog.h"
#include "fig_sheet.h"
#include "fig_menu.h"
#include "fig_top_bar.h"
#include "fig_store.h"
#include "fig_settings.h"
#include "fig_imu.h"
#include "fig_place.h"
#include "fig_console.h"
#include "fig_image.h"
#include "fig_hw.h"
#include "fig_ongoing.h"

// The C SDK's version.
#define FIG_API_MAJOR 0
#define FIG_API_MINOR 1

enum { FIG_HOLD_DOWN, FIG_HOLD_UP };

typedef struct fig_app {
    const char *id, *name;
    int icon;                                      // an OS icon (FIG_ICON_*), or −1 and draw_icon
    /// Its own icon, centred on (cx, cy) in a size px circle (the notifications).
    void (*draw_icon)(const fig_xf_t *f, float a, float cx, float cy, float size);
    uint32_t seed;                                 // its accent: its screens' colour scheme
    uint32_t (*seed_now)(void);                    // or a seed that changes (NULL: seed)
    void (*on_start)(void);                        // once, after the OS's services are up
    /// Every frame while the screen is on, whatever shows (background work). While it's off the frame loop
    /// sleeps: on_frame runs only for an app with an ongoing activity (once a second) and at the time it asked for with
    /// fig_wake_at (a timer's end, an alarm's next ring); dt is then at most 0.1 s: read fig_now() for the time.
    void (*on_frame)(float dt);
    void (*on_open)(void);                         // opened from the launcher: push its first screen
    /// The top button held 360 ms (FIG_HOLD_DOWN) and let go (FIG_HOLD_UP) while one of its screens is on top (and that
    /// screen's top_hold didn't take it): true when it takes it. (The bottom button is the system's.)
    bool (*on_hold)(int event);
    /// The top button pressed while one of its screens is on top (and that screen's top_press didn't take it): true
    /// when it takes it; not taken, the OS goes back to the launcher.
    bool (*on_top_press)(void);
    /// The screen locked (the bottom button's second press): stop what shouldn't go on unseen.
    void (*on_lock)(void);
    /// The launcher's state on its icon: a count badge (0: none) and a progress ring (0…1 of something running; < 0:
    /// none). NULL: none.
    int (*badge)(void);
    float (*progress)(void);
    /// Its icon as rendered artwork (ui/app_icon.h: tools/gen-app-icons.py makes it from an SVG): the launcher and the
    /// notifications draw it. NULL: draw_icon, else .icon on a disc.
    const fig_app_icon_t *icon_image;
    /// Bytes its data may take in the store (fig_store.h); 0: FIG_STORE_QUOTA_DEFAULT (256 KB).
    uint32_t store_quota;
    /// The parts it can't work without (FIG_HW_* or'ed, fig_hw.h; Android's required features): on a board without
    /// them the OS leaves it out (no launcher entry; its on_start doesn't run). 0: none.
    uint32_t needs;
} fig_app_t;

#define FIG_APP_ID_MAX 23
/// Adds an app, from main before fig_run. FIG_OK, or an error, also logged and shown on the screen at boot: FIG_ERR_ARG
/// (no id, a bad id, no name), FIG_ERR_EXISTS (its id is taken), FIG_ERR_FULL (32 apps at most).
fig_err_t fig_app_register(const fig_app_t *app);
int fig_app_count(void);
const fig_app_t *fig_app_at(int i);
/// The app whose screen is on top (NULL: the system's).
const fig_app_t *fig_app_foreground(void);
uint32_t fig_app_seed(const fig_app_t *app);

// ----- notifications: a card that slides down over whatever shows (4 s), with a sound; the last 20 are kept -----

void fig_notify(const fig_app_t *app, const char *title, const char *text, void (*on_tap)(void *ctx), void *ctx);
/// The same, with up to 32 bytes of data copied into the notification: on_tap gets a pointer to that copy, so
/// it stays right for as long as the notification is kept. on_tap NULL: the app's on_open.
void fig_notify_with(const fig_app_t *app, const char *title, const char *text, void (*on_tap)(void *data), const void *data, int n);
/// The same, with an optional full detail text: when on_tap is NULL a notification without an app's on_open opens a
/// scrollable detail dialog instead of being dismissed when tapped.
void fig_notify_detail(const fig_app_t *app, const char *title, const char *text, const char *detail,
                       void (*on_tap)(void *data), const void *data, int n);

// ----- the OS -----

/// Boots the board and the services, starts the apps, and runs the frame loop (never returns).
void fig_run(void);
/// The system's own seed (its screens' colours: setting "seed", else #8858F8).
uint32_t fig_system_seed(void);
/// Seconds since boot, as the frame loop counts them.
double fig_now(void);
/// The screen is off (two presses of the bottom button); any button press or a touch turns it back on, on the
/// launcher (the app's screens leave the stack: save state in on_lock).
bool fig_locked(void);
/// While the screen is off, run the app's on_frame at fig_now() ≥ t: a timer's end, an alarm's next ring
/// (without it, on_frame doesn't run with the screen off unless the app has an ongoing activity). One time per app: a
/// later call replaces it; t < 0 clears it; it's used up when on_frame runs at or after it. Call it on the frame loop.
void fig_wake_at(const struct fig_app *app, double t);
/// The screen goes off by itself after "Screen off after" (15 s by default) with no touch or press, dimming for its
/// last 3 s. While `on` and one of the app's screens is on top, it stays on: call it every frame with the condition
/// (a game while it's played, a timer's last 10 s and while it rings), never with a constant true (the lint fails it).
/// The OS turns the screen off anyway 10 minutes after the last touch or press.
void fig_screen_keep_on(const struct fig_app *app, bool on);
/// The power menu (the bottom button's hold): Lock, Restart, Turn off, Cancel.
void fig_power_menu(void);
/// Start the 1.8 s shutdown / restart transition; callable from the loop task or the console task.
/// The frame loop plays it and then calls board_power_off() or esp_restart().
void fig_power_begin(bool off);
/// True while that transition is running: the OS swallows input and covers every layer with the animation.
bool fig_power_anim_up(void);
/// Draw that transition last in draw_all(): black veil, progress ring, icon and cn24 label.
void fig_power_draw(void);
/// OS-internal: ask the frame loop to open the app with this id (deferred like the console's `open`). Only call
/// from the loop task.
void fig__app_request_open(const char *id);
/// OS-internal: ask the frame loop to leave this app's screen if it is in front (deferred like open).
void fig__app_request_close(const char *id);
/// The OS's own screen, for apps that link to it: the app launcher (the root).
extern const fig_screen_t FIG_SCREEN_LAUNCHER;
