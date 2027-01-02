// The OS: boots the board and the services, keeps the apps, and runs the frame loop: input (the notification card,
// then a dialog, then the screens), the buttons (nav-model §1.1: the top one the app's, the bottom one the system's),
// every app's background work, the screens through nav, the dialogs and the TimeText over them. With the screen off the
// loop sleeps (pm.h) until a button, a touch, an event for it or the next thing due.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#include "fig_os.h"
#include "fig_features.h"                               // FIG_FEATURE_NEVER_SLEEP (build-time screen-off switch)
#include "fig_hw.h"
#include "board.h"
#include "fig_store_int.h"
#include "fig_perm_int.h"
#include "console.h"
#include "fig_dialog.h"
#include "menu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pm.h"
#include "fig_device.h"
#include "fig_store.h"
#include "store.h"
#include "logring.h"
#include "recovery.h"
#include "fig_home.h"
#include "fig_notify.h"
#include "figos.h"
#include "fig_perm.h"
#include "widgets.h"
#include "voice.h"                                      // PLAN-019: offline speech (no-op on HOST/CrowPanel)

static const char *TAG = "figos";

extern const fig_screen_t FIG_SCREEN_FACE;

// ----- apps -----

#include "fig_wasm.h"
#define MAXAPPS FIG_APPS_MAX             // built-in and installed (fig_wasm.h: 16 + 16; 17 bytes of internal RAM each)
static const fig_app_t *apps[MAXAPPS];
static int napps;
static const fig_app_t *offApps[MAXAPPS];  // registered but not started: quarantined (recovery.h), or all in safe mode
static int noff;
const fig_app_t *fig__app_any(const char *id)
{
    for (int i = 0; i < napps; i++) if (!strcmp(apps[i]->id, id)) return apps[i];
    for (int i = 0; i < noff; i++) if (!strcmp(offApps[i]->id, id)) return offApps[i];
    return NULL;
}
/// After recovery_early: quarantined apps (and in safe mode or a reset, every app) leave the list everything else
/// reads (the launcher, tiles, faces, Link, on_frame).
static void apps_filter(void)
{
    int k = 0;
    bool none = fig_safe_mode() || fig_resetting();
    for (int i = 0; i < napps; i++) {
        if (none || recovery_quarantined(apps[i]->id)) { offApps[noff++] = apps[i]; continue; }
        apps[k++] = apps[i];
    }
    napps = k;
}

static float wakeAt[MAXAPPS];         // fig_wake_at (−1: none; float seconds: ~8 ms steps after a day up, enough)
static float bgLast[MAXAPPS];        // the last on_frame with the screen off (an ongoing activity's once a second)

static char regError[96];             // the first app that couldn't be registered: said on the screen at boot
static fig_err_t reg_refuse(const char *id, fig_err_t e, const char *why)
{
    ESP_LOGE(TAG, "app \"%s\" not registered: %s", id ? id : "?", why);
    if (!regError[0]) snprintf(regError, sizeof regError, "%s: %s", id ? id : "An app", why);
    return e;
}
static bool id_ok(const char *id)
{
    size_t n = id ? strlen(id) : 0;
    if (!n || n > FIG_APP_ID_MAX || !((id[0] >= 'a' && id[0] <= 'z'))) return false;
    for (size_t i = 0; i < n; i++) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    }
    return true;
}
fig_err_t fig_app_register(const fig_app_t *app)
{
    if (!app) return reg_refuse(NULL, FIG_ERR_ARG, "no app");
    if (!id_ok(app->id)) return reg_refuse(app->id, FIG_ERR_ARG, "its id must be a-z, 0-9, _ - . (a letter first, at most 23)");
    if (!app->name || !app->name[0]) return reg_refuse(app->id, FIG_ERR_ARG, "it has no name");
    for (int i = 0; i < napps; i++) if (!strcmp(apps[i]->id, app->id)) return reg_refuse(app->id, FIG_ERR_EXISTS, "its id is taken");
    if (napps >= MAXAPPS) return reg_refuse(app->id, FIG_ERR_FULL, "the device holds 32 apps");
    wakeAt[napps] = -1;
    apps[napps++] = app;
    return FIG_OK;
}
void fig_wake_at(const fig_app_t *app, double t) { for (int i = 0; i < napps; i++) if (apps[i] == app) wakeAt[i] = t < 0 ? -1 : (float)t; }
static bool keepOn[MAXAPPS];          // fig_screen_keep_on (API 1.18)
void fig_screen_keep_on(const fig_app_t *app, bool on) { for (int i = 0; i < napps; i++) if (apps[i] == app) keepOn[i] = on; }
void fig__app_unregister(const fig_app_t *app)   // (an installed app removed: fig_wasm.h)
{
    for (int i = 0; i < napps; i++) if (apps[i] == app) {
        for (int k = i; k + 1 < napps; k++) { apps[k] = apps[k + 1]; wakeAt[k] = wakeAt[k + 1]; bgLast[k] = bgLast[k + 1]; keepOn[k] = keepOn[k + 1]; }
        napps--;
        return;
    }
}
int fig_app_count(void) { return napps; }
const fig_app_t *fig_app_at(int i) { return i >= 0 && i < napps ? apps[i] : NULL; }
const fig_app_t *fig_app_foreground(void) { return fig_nav_depth() ? fig_nav_top()->app : NULL; }
uint32_t fig_app_seed(const fig_app_t *app) { return !app ? fig_system_seed() : app->seed_now ? app->seed_now() : app->seed; }

static uint32_t systemSeed = 0x8858F8;
uint32_t fig_system_seed(void) { return systemSeed; }

bool fig_input_log;                    // console `inputlog on|off`: detailed @I input diagnostics (board.c + os.c)
static double t0;
double fig_now(void) { return esp_timer_get_time() / 1e6 - t0; }
static double now(void) { return esp_timer_get_time() / 1e6; }

// ----- the heartbeat: where the frame loop is when it stops -----

static volatile const char *phase = "start";
static volatile uint32_t loops;
static volatile bool asleep;          // the loop waits on purpose (the screen off: pm_wait)

// PLAN-023 diag: a snapshot of the every-5 s frame-rate log (below, in the frame loop), copied where the numbers are
// already computed so a `$DIAG` can print the rate on demand without touching the hot loop. fig__perf_diag reads it.
static float diag_loops_ps, diag_drawn_ps, diag_loop_ms;
static int diag_skipped, diag_retained, diag_depth;
static int64_t diag_stat_us;          // esp_timer when the window was snapshotted (0: never yet)
static char diag_screen[32];

static void heartbeat(void *arg)
{
    uint32_t seen = 0;
    int still = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(asleep ? 4000 : 1000));
        if (asleep) { still = 0; seen = loops; continue; }
        // before the first frame the loop hasn't started: a boot step (the store's open, Link's keys) taking a few
        // seconds is slow, not stuck, so it is a warning and only from 5 s; once the loop runs, 2 s still is an error
        if (loops == seen) {
            ++still;
            if (loops == 0) { if (still >= 5) ESP_LOGW(TAG, "boot slow: %d s in %s", still, (const char *)phase); }
            else if (still >= 2) ESP_LOGE(TAG, "frame loop stuck %d s in: %s", still, (const char *)phase);
        }
        else still = 0;
        seen = loops;
    }
}

// PLAN-020 2c: boot-stage memory probe. heap_caps_get_minimum_free_size is cumulative since boot, so
// printing it at each stage shows which stage bottoms int8/intDMA out — the point of staggering.
static void boot_mem_probe(const char *at)
{
#ifndef HOST
    ESP_LOGI(TAG, "[BOOTMEM] %s: int free %u largest %u minEver %u | DMA free %u largest %u minEver %u | psram free %u",
             at,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
#else
    (void)at;
#endif
}

// The board is set up from core 1: the panel's SPI interrupt lands on the core that sets it up, and the task that
// sends frames runs there too. With the interrupt on the other core, a send could wait for ever (Muse SDK's note in
// muse_lcd_bands.c; it froze here after a burst of taps).
static void setup_on_core1(void *done)
{
    ESP_LOGI(TAG, "setting up the board on core %d", xPortGetCoreID());
    board_init();
    gfx_init();
    xSemaphoreGive((SemaphoreHandle_t)done);
    vTaskDelete(NULL);
}

// ----- the lock: the screen off, any button press or a touch turns it back on (on the same screen) -----

static bool locked;
static double wokeAt = -1;            // a second full repaint 150 ms after waking (the panel's sleep-out settles)
static bool swallowTouch;             // the touch that woke it is used up until the finger lifts
static bool lockedButtonsOnly;        // active screen off: touch disabled, only the two physical buttons wake

bool fig_locked(void) { return locked; }

static double lockedAt = -10;         // the panel needs ≥ 120 ms between sleep in and sleep out (CO5300)
static bool touchClear;               // locked: a no-touch sample seen (only then can a touch wake it)
static bool touchOn;                  // the last touch sample (locked: the loop polls while a finger is down)
static int64_t wakeEdge;              // the input edge that woke it (µs; pm_woken_at), until its first frame is out
static int64_t edgeAt;                // the latest wait's edge or kick, kept across the 30 ms polls that may follow it
static float wakePanelMs;             // that edge → the panel on

static void lock(double tn, bool buttonsOnly)
{
    if (locked) return;
    // whatever a finger was doing is dropped (no tap fires on wake); apps stop what shouldn't go on unseen
    fig_nav_touch_cancel(); fig_dialog_touch_cancel(); fig_notify_touch_cancel(); fig_call_touch_cancel();
    for (int i = 0; i < napps; i++) if (apps[i]->on_lock) { const void *b = fig__blame_push(apps[i]); apps[i]->on_lock(); fig__blame_pop(b); }
    gfx_wait_idle(100);                // both frames sent before the panel sleeps
    // no finger on the glass as it locks (the timer's lock, two presses): the next touch wakes it; one still down must
    // lift first
    locked = true; lockedAt = tn; touchClear = !touchOn;
    lockedButtonsOnly = buttonsOnly;
    touchOn = false; swallowTouch = false;
    board_wake_buttons_only(buttonsOnly);
    for (int i = 0; i < napps; i++) bgLast[i] = (float)fig_now();
    board_screen(false);
    { extern void fig__leds_lock(bool l); fig__leds_lock(true); }
    fig__imu_screen(false);            // the motion sensor off, whoever started it
    pm_screen(false);                  // the CPU free to slow down and sleep (pm.h)
    pm_log('l', 0, 0);
    ESP_LOGI(TAG, "%s", buttonsOnly ? "screen off (buttons only)" : "locked");
}

/// The screen off now (quick settings' Lock tile, on a board with no second button).
static volatile bool lockReq, lockButtonsReq;
void fig__lock_now(void) { lockReq = true; }
/// Active screen off (quick settings' Screen off tile): touch disabled, either physical button wakes it.
void fig__screen_off_now(void) { lockButtonsReq = true; }

static void input_trace(const char *fmt, ...);   // defined below, after the button state

static void wake(double tn)
{
    if (!locked) return;
    board_wake_buttons_only(false);    // touch back on before the first frame
    lockedButtonsOnly = false;
    pm_screen(true);                   // full speed first: the rest of the wake runs at 240 MHz
    double since = tn - lockedAt;
    if (since < 0.12) vTaskDelay(pdMS_TO_TICKS((int)((0.12 - since) * 1000) + 1));
    locked = false;
    board_screen(true);
    { extern void fig__leds_lock(bool l); fig__leds_lock(false); }
    fig__imu_screen(true);
    // it wakes on the watch face (as Wear does after the screen locks; 2026-10-24), with the face's wake motion:
    // dialogs and menus put away, the stack down to its root (the face, or the app made the face) at once, no motion
    fig_dialogs_close_now();
    fig_nav_jump(NULL);
    fig__home_reset();
    gfx_invalidate();
    wokeAt = tn;
    int64_t tus = esp_timer_get_time();
    wakeEdge = edgeAt && tus - edgeAt < 1000000 ? edgeAt : pm_woken_at();   // (a press played from the console starts 20 ms after its kick)
    edgeAt = 0;
    wakePanelMs = wakeEdge ? (esp_timer_get_time() - wakeEdge) / 1000.0f : 0;
    fig__face_wake();                  // the face's wake motion (when it shows)
    extern void fig__screen_timer_reset(double tn);
    fig__screen_timer_reset(tn);       // full brightness, the screen-off timer from now
    input_trace("wake since=%.3f", since);
    ESP_LOGI(TAG, "woke");
}

// ----- buttons (nav-model §1.1). Top: the foreground app's while one of its screens is on top; on the system's own
// surfaces it switches between the watch face and the launcher; over quick settings or a dialog it puts them away and
// goes no further. Bottom: the system's (2026-10-24): one press shows the launcher 250 ms after its release
// (unless a second press comes: then the launcher never shows); a second press within those 250 ms locks, as it goes
// down; a 500 ms hold opens the power menu. While locked, any press of either button (or a tap) wakes the screen on the watch face and is
// used up. -----

#define TOP_HOLD 0.36
#define BOTTOM_HOLD 0.5
#define KNOB_POWER_HOLD 0.8
#define DOUBLE_WINDOW 0.25      // from the first release to the second press. Android's multi-press timeout is 300 ms
                                // (ViewConfiguration); a deliberate double press of a device button comes back down
                                // in ~100-200 ms, and the launcher should feel at once: 250 ms

static struct { bool was, held, taken, used, power; double t0; const fig_screen_t *s; const fig_app_t *app; int by; } top;
static struct { bool was, held, used; int presses; double t0, up; } bot;   // presses: 1 after a first press's release

// L2: minimum gap between system-level face <-> launcher flips. A phantom key release (or a bouncing BOOT click)
// must not be able to flip the two surfaces back and forth; BLE/console/nav transitions are unaffected.
#define SYS_FLIP_COOLDOWN 0.8
static double lastSysFlip = -1e9;

// L3: one low-rate serial line per key-driven system flip (or cooldown rejection) to identify the real trigger
// on the next repro. logring_diag() prints to the console and only feeds the ring (BLE "#LG,") while remote logging is on.
static void key_trace(const char *src, double held, double gap, bool allowed, const char *from, int depth)
{
    logring_diag("@K %.3f %s sysFlip held=%.3f gap=%.3f %s from=%s depth=%d", now(), src, held, gap,
                 allowed ? "allow" : "COOLDOWN", from ? from : "-", depth);
}
// Detailed input-chain trace, enabled by `inputlog on` or the iOS remote-log switch (off by default: zero noise).
static void input_trace(const char *fmt, ...)
{
    if (!fig_input_log) return;
    va_list ap;
    va_start(ap, fmt);
    char line[480];
    int n = snprintf(line, sizeof line, "@I %.3f ", now());
    if (n > 0 && n < (int)sizeof line) vsnprintf(line + n, (size_t)(sizeof line - n), fmt, ap);
    va_end(ap);
    logring_diag("%s", line);
}
// Which handler consumed a top-button tap (before the system-level flip check).
#define TOP_CONSUME(who) input_trace("top_press consumer=%s screen=%s depth=%d", who, \
                                     fig_nav_top()->name ? fig_nav_top()->name : "-", fig_nav_depth())

// ----- the screen lock (童锁): the display stays on, every touch and button is frozen, a lock badge shows at 12
// o'clock; holding the bottom (BOOT) key clears it. Entered from the power menu's Lock button (power.c: a tap, so
// BOOT is already released when it engages - the bot re-baseline below stops that press from unlocking at once). -----
static bool screenLock;
void fig__screen_lock(bool on)
{
    if (screenLock == on) return;
    screenLock = on;
    if (on) {                                   // drop what a finger or a sheet was doing, then freeze interaction
        fig_nav_touch_cancel(); fig_dialog_touch_cancel(); fig_notify_touch_cancel(); fig_call_touch_cancel();
        fig_dialogs_close_now(); if (fig_menu_up()) fig_menu_close();
        top.was = board_top(); bot.was = board_bottom();
        bot.held = false; bot.presses = 0;
    }
    gfx_invalidate();
}

/// show_face (nav-model §1, §4.7): screens above the face go with the home motion; with none, from another page of the
/// home the face zooms in; on the face, a nudge (a press always does something visible).
static void show_face(void)
{
    fig_sfx(FIG_SFX_CLICK);
    fig_dialogs_close_now();
    fig_nav_home();
    if (fig_nav_root() != &FIG_SCREEN_FACE) return;                 // an app is the face: its screen is home
    if (fig_nav_depth() > 1) fig__home_reset();
    else fig__home_press();
}

/// show_launcher: a shell switch to the app launcher over the face (back from it is the face). From the face's other
/// pages the pager goes to the face first, under it. Already showing: it stays.
static void show_launcher(void)
{
    fig_sfx(FIG_SFX_CLICK);
    fig_dialogs_close_now();
    if (fig_nav_top() == &FIG_SCREEN_LAUNCHER && !fig_nav_moving()) return;
    fig__home_reset();
    fig_nav_launcher();
}

/// The system's own surfaces, where the top button is the OS's: the home (face, notifications, tiles) and the launcher.
static bool system_surface(const fig_screen_t *s) { return s == &FIG_SCREEN_FACE || s == &FIG_SCREEN_LAUNCHER; }
/// The home: the face, or the app the user made the face (its screen is the root; its top hold stays the app's).
static bool is_home(const fig_screen_t *s) { return s == &FIG_SCREEN_FACE || (fig_nav_depth() == 1 && s == fig_nav_root()); }

/// A top press: what covers the screen goes first (the power menu, quick settings, a dialog); then the app's; then the
/// system's switch.
static void top_press(void)
{
    if (fig_nav_moving()) fig_nav_settle();                                  // mid-motion: where it was going decides
    const fig_screen_t *s = fig_nav_top();
    if (fig_power_menu_up()) { TOP_CONSUME("power_menu"); fig_power_menu_close(); return; }
    if (s == &FIG_SCREEN_QS) { TOP_CONSUME("qs"); fig_sfx(FIG_SFX_CLICK); fig_nav_back(); return; }
    if (fig_dialog_any()) {
        TOP_CONSUME("dialog");
        fig_sfx(FIG_SFX_CLICK);
        if (fig_alert_up()) fig_alert_put_away(); else fig_dialogs_close_now();
        return;
    }
    if (fig_menu_up()) { TOP_CONSUME("menu"); fig_sfx(FIG_SFX_CLICK); fig_menu_close(); return; } // an open menu sheet goes first
    // On a board whose one button is its knob (the CrowPanel), its press is home, as a Wear crown's: apps get its turn
    // (.rotary) and its hold (.on_hold), not its press. The system's own screens still take it (the launcher opens the
    // app in focus; the face's picker puts itself away).
    bool crown = fig_has(FIG_HW_KNOB);
    if (s->top_press && !(crown && s->app)) {
        const fig_screen_t *was = s;
        if (was->top_press()) { TOP_CONSUME("screen"); return; }
    }
    const fig_app_t *app = s->app;
    if (app && app->on_top_press && !crown) {
        const void *b = fig__blame_push(app); bool t = app->on_top_press(); fig__blame_pop(b);
        if (t) { TOP_CONSUME("app"); return; }
    }
    double nowT = now(), gap = nowT - lastSysFlip, held = nowT - top.t0;
    const char *from = s->name ? s->name : "-";
    int depth = fig_nav_depth();
    if (gap < SYS_FLIP_COOLDOWN) { key_trace("top", held, gap, false, from, depth); return; } // L2: ignore a rapid phantom release
    lastSysFlip = nowT;
    key_trace("top", held, gap, true, from, depth);
    if (is_home(s)) { show_launcher(); return; }                                // the face, notifications, tiles
    if (s == &FIG_SCREEN_LAUNCHER) { show_face(); return; }
    show_face();                                                                 // an app's screen, a system setting
}

/// The hold goes to the screen on top, else its app; the release goes to whichever took the hold. Nothing over quick
/// settings or the power menu.
static bool top_hold_to_app(int ev)
{
    if (ev == FIG_HOLD_DOWN) {
        top.s = fig_nav_top(); top.app = top.s->app; top.by = 0;
        if (fig_power_menu_up() || top.s == &FIG_SCREEN_QS || system_surface(top.s) || fig_menu_up()) return false;   // (nor under a blind)
        if (top.s->top_hold && top.s->top_hold(ev)) { top.by = 1; return true; }
        if (top.app && top.app->on_hold) {
            const void *b = fig__blame_push(top.app); bool t = top.app->on_hold(ev); fig__blame_pop(b);
            if (t) { top.by = 2; return true; }
        }
        return false;
    }
    if (top.by == 1) top.s->top_hold(ev);
    else if (top.by == 2) { const void *b = fig__blame_push(top.app); top.app->on_hold(ev); fig__blame_pop(b); }
    return top.by != 0;
}

// ----- the screen-off timer (Settings › Display › Screen off after; API 1.18): after N seconds with no touch or press
// the screen locks as two bottom presses do (the low-power state; it wakes on the face). For its last 3 s it dims to
// 40 % of the brightness (Wear and Android do); a touch or press puts it back. An app keeps it on with
// fig_screen_keep_on while one of its screens is on top, for at most 10 minutes after the last touch or press. Not
// while a finger is down, a button held, the mic recording or the gesture tour showing. -----

#define DIM_S 3.0
#define KEEP_ON_CAP_S 600.0
#define ROBOT_SAVER_DEF_S 300         // 默认表盘静置 5 分钟:自动打开机器人表情屏保(设置页可改/永不)
static double idleFrom, lastInput;    // when the idle time started (input, or a keep-on ending); the last input
static int offAfter = -1;             // seconds; 0: never
static int saverAfter = -1;           // 屏保静置秒数; 0: never (设置 "scr.saver")
static bool dimmed, capSaid;

int fig_screen_off_after(void)
{
#if defined(HOST) && FIG_FEATURE_NEVER_SLEEP
    return 0;                                           // 模拟器调试:常亮。板端不再编译期强制,改由 screen_timer 按供电方式运行时决定(USB 常亮,电池走下面的定时器)
#else
    if (offAfter < 0) {
        char v[8] = "";
#ifdef HOST
        extern int host_realtime;                          // the harness's scenarios: off unless they set it
        offAfter = settings_get("scr.off", v, sizeof v) ? atoi(v) : host_realtime ? 15 : 0;
#else
        offAfter = settings_get("scr.off", v, sizeof v) ? atoi(v) : 15;
#endif
        if (offAfter < 0 || offAfter > 3600) offAfter = 15;
    }
    return offAfter;
#endif
}
void fig_screen_off_after_set(int sec)
{
    char v[8];
    offAfter = sec;
    snprintf(v, sizeof v, "%d", sec);
    settings_set("scr.off", v);
    idleFrom = now();                                       // a new length counts from now
}

int fig_robot_saver_after(void)
{
    if (saverAfter < 0) {
        char v[8] = "";
        saverAfter = settings_get("scr.saver", v, sizeof v) ? atoi(v) : ROBOT_SAVER_DEF_S;
        if (saverAfter < 0 || saverAfter > 3600) saverAfter = ROBOT_SAVER_DEF_S;
    }
    return saverAfter;
}
void fig_robot_saver_after_set(int sec)
{
    char v[8];
    saverAfter = sec;
    snprintf(v, sizeof v, "%d", sec);
    settings_set("scr.saver", v);
}

bool fig__screen_dimmed(void) { return dimmed; }
static void dim(bool on)
{
    if (on == dimmed) return;
    dimmed = on;
    int full = fig_brightness() * 100 / 8;
    board_brightness(on ? full * 2 / 5 : full);
}

void fig__screen_timer_reset(double tn) { idleFrom = lastInput = tn; capSaid = false; dim(false); }

// 机器人屏保的握手:os.c 只发请求,由 robot app 决定播哪款表情,结束后回调重置 5 分钟静置计时。
static bool saverPending;
bool fig__screensaver_take(void) { bool p = saverPending; saverPending = false; return p; }
void fig__screensaver_done(void) { saverPending = false; fig__screen_timer_reset(now()); }

// 下拉菜单的一键常亮:不写设置、不持久化,每次开机默认关闭;打开后不论 USB 还是电池都不自动息屏或调暗。
static bool alwaysAwake;
bool fig__always_awake(void) { return alwaysAwake; }
void fig__always_awake_set(bool on) { alwaysAwake = on; fig__screen_timer_reset(now()); }

static void screen_timer(double tn, bool input)
{
    if (locked) return;
    if (input) { idleFrom = lastInput = tn; capSaid = false; }
    int after = fig_screen_off_after();
    // USB 供电常亮(VBUS 每 ~1s 轮询一次:board_battery 走 I2C,不逐帧读)。电池供电时 usbPowered=false,走下面的定时器。
    static bool usbPowered; static double usbAt;
    if (tn - usbAt >= 1.0) { bool u = false; board_battery(&u, NULL); usbPowered = u; usbAt = tn; }
    const fig_app_t *fg = fig_app_foreground();
    // 巡航/导航界面:导航要一直显示,不受供电方式和 10 分钟上限约束。
    bool nav = fg && fg->id && (!strcmp(fg->id, "cruise") || !strcmp(fg->id, "navigate"));
    bool exempt = after <= 0 || usbPowered || alwaysAwake || nav || fig_tour_on() || fig_mic_live() || audio_recording() || audio_speaking();   // (speaking: a spoken reply playing)
    bool keep = false;
    for (int i = 0; i < napps && fg; i++) if (apps[i] == fg && keepOn[i]) keep = true;
    if (keep && tn - lastInput >= KEEP_ON_CAP_S) {
        if (!capSaid) { capSaid = true; ESP_LOGW(TAG, "%s kept the screen on 10 min after the last touch: the timer runs again", fg->id); }
        keep = false;
    }
    if (exempt || keep) { idleFrom = tn; dim(false); return; }
    double idle = tn - idleFrom;
    if (idle >= after) { ESP_LOGI(TAG, "screen off after %d s", after); lock(tn, false); return; }
    dim(idle >= after - DIM_S);
}

static void buttons(double tn)
{
    if (fig_power_anim_up()) return;                  // PLAN-035: swallow all input once shutdown / restart has begun
    if (fig_resetting()) {                            // a reset runs: a press only turns the screen on
        bool t = board_top(), b = board_bottom();
        if (((t && !top.was) || (b && !bot.was)) && locked) wake(tn);
        top.was = t; bot.was = b;
        return;
    }
    if (fig_safe_mode()) {
        // no launcher, face or apps. A press turns the screen on; the top button puts a dialog away; the bottom
        // button's press too, and its hold is the power menu, as everywhere (Leave safe mode, Restart, Turn off)
        bool t = board_top(), b = board_bottom();
        if (t && !top.was) { if (locked) wake(tn); else if (fig_dialog_any()) fig_dialogs_close_now(); }
        if (b && !bot.was) {
            recovery_press(esp_timer_get_time() / 1e6);
            bot.t0 = tn; bot.held = false; bot.used = locked;
            if (locked) wake(tn); else if (fig_dialog_any() && !fig_power_menu_up()) { fig_dialogs_close_now(); bot.used = true; }
        }
        if (b && !bot.used && !bot.held && tn - bot.t0 >= BOTTOM_HOLD) { bot.held = true; fig_sfx(FIG_SFX_CLICK); fig_power_menu(); }
        if (!b && bot.was) bot.used = false;
        top.was = t; bot.was = b;
        return;
    }
    if (screenLock) {                            // frozen: the only action is a bottom (BOOT) hold to unlock
        bool b = board_bottom();
        if (b && !bot.was) { bot.t0 = tn; bot.held = false; }
        if (b && !bot.held && tn - bot.t0 >= BOTTOM_HOLD) { bot.held = true; fig_sfx(FIG_SFX_CLICK); fig__screen_lock(false); }
        top.was = board_top(); bot.was = b;
        return;
    }
    if (fig_call_up()) {                         // PLAN-029: an incoming call owns both buttons (mute on press)
        bool t = board_top(), b = board_bottom();
        if ((t && !top.was) || (b && !bot.was)) { fig_call_dismiss(); bot.presses = 0; }
        top.was = t; bot.was = b;
        return;
    }
    // top
    bool on = board_top();
    if (on && !top.was) {
        top.t0 = tn; top.held = top.taken = top.power = false; top.used = locked;
        input_trace("top down used=%d locked=%d screen=%s", (int)top.used, (int)locked,
                    fig_nav_top()->name ? fig_nav_top()->name : "-");
        if (locked) wake(tn);
    }
    if (on && !top.used && !top.held && tn - top.t0 >= TOP_HOLD) {
        top.held = true; top.taken = top_hold_to_app(FIG_HOLD_DOWN);
        input_trace("top hold taken=%d screen=%s", (int)top.taken,
                    fig_nav_top()->name ? fig_nav_top()->name : "-");
    }
    // a knob's long press (its board has no reachable bottom button: the CrowPanel's BOOT is on its back): the power
    // menu, when the app in front didn't take the hold
    if (on && top.held && !top.taken && !top.power && fig_has(FIG_HW_KNOB) && tn - top.t0 >= KNOB_POWER_HOLD) {
        top.power = true; fig_sfx(FIG_SFX_CLICK); fig_power_menu();
    }
    if (!on && top.was && !top.used) {
        input_trace("top up held=%d held_s=%.3f", (int)top.held, tn - top.t0);
        if (top.held) { if (top.taken) top_hold_to_app(FIG_HOLD_UP); }
        else top_press();
    }
    top.was = on;

    // bottom
    on = board_bottom();
    if (on && !bot.was) {
        recovery_press(esp_timer_get_time() / 1e6);    // five presses in the first 10 s after boot: safe mode (recovery.h)
        bot.t0 = tn; bot.held = false; bot.used = locked;
        input_trace("bot down used=%d locked=%d presses=%d", (int)bot.used, (int)locked, bot.presses);
        if (locked) { wake(tn); bot.presses = 0; }
        else if (bot.presses == 1 && tn - bot.up <= DOUBLE_WINDOW) {           // the second press: the screen off now
            bot.presses = 0; bot.used = true;
            input_trace("bot double -> lock");
            lock(tn, false);
        } else bot.presses = 0;
    }
    if (on && !bot.used && !bot.held && tn - bot.t0 >= BOTTOM_HOLD) {
        bot.held = true; bot.presses = 0;
        input_trace("bot hold -> power_menu");
        fig_sfx(FIG_SFX_CLICK);
        fig_power_menu();
    }
    if (!on && bot.was && !bot.used && !bot.held) { bot.presses = 1; bot.up = tn; }   // one press: a second may still come
    if (!on && bot.presses == 1 && tn - bot.up > DOUBLE_WINDOW) {              // it didn't
        bot.presses = 0;
        double gap = tn - lastSysFlip, held = bot.up - bot.t0;
        const char *from = fig_nav_top()->name ? fig_nav_top()->name : "-";
        int depth = fig_nav_depth();
        input_trace("bot up held_s=%.3f gap=%.3f", held, gap);
        if (gap >= SYS_FLIP_COOLDOWN) {
            lastSysFlip = tn; key_trace("bot", held, gap, true, from, depth); show_launcher();
        } else key_trace("bot", held, gap, false, from, depth);
    }
    if (!on && bot.was) bot.used = false;
    bot.was = on;
}

// ----- the developer kit's board commands (the simulator's words): info, open APP, home -----
// They run on the console's task; open and home are handed to the frame loop.

static volatile int devReq;                      // 1 open, 2 home, 3 tour, 4 notify, 5 face, 6 lock, 7 close (devApp)
static const fig_app_t *volatile devApp;

void fig__info_diag(void)
{
    const fig_app_t *fg = fig_app_foreground();
    printf("@OK info {\"screen\": \"%s\", \"page\": %d, \"notifications\": %d, \"tour\": %s, \"app\": \"%s\", \"depth\": %d, \"moving\": %s, \"dialog\": %s, \"locked\": %s, "
           "\"t\": %.3f, \"internal_free\": %u, \"internal_lowest\": %u}\n",
           fig_nav_top()->name, fig__home_page(), fig_notes_count(), fig_tour_on() ? "true" : "false", fg ? fg->id : "system", fig_nav_depth(), fig_nav_moving() ? "true" : "false", fig_dialog_any() ? "true" : "false",
           locked ? "true" : "false", fig_now(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

static void cmd_info(const char *a, const char *b)
{
    (void)a; (void)b;
    fig__info_diag();
}

// textmem: 共享字模/文本光栅化器的 PSRAM 拆分,用于定位首次进入中文界面时的一次性跳变
static void cmd_textmem(const char *a, const char *b)
{
    (void)a; (void)b;
    text_stats_t ts;
    text_stats(&ts);
    int ch = 0, cm = 0, ck = 0;
    ct_stats(&ch, &cm, &ck);
    size_t ct = ct_psram();
    size_t total = ts.fixed_bytes + ts.arena_bytes + ts.gtab_bytes + ts.layer_bytes + ct;
    printf("@OK text total=%uK fixed=%uK arena=%uK(used=%u) gtab=%uK layers=%uK(n=%d) curved=%uK(k=%d) "
           "glyphs=%d flips=%d hit/miss=%d/%d layer_hit/miss=%d/%d psram_free=%uK largest=%uK\n",
           (unsigned)(total / 1024), (unsigned)(ts.fixed_bytes / 1024), (unsigned)(ts.arena_bytes / 1024),
           (unsigned)ts.glyph_arena_used, (unsigned)(ts.gtab_bytes / 1024), (unsigned)(ts.layer_bytes / 1024),
           ts.layers, (unsigned)(ct / 1024), ck, ts.glyphs, ts.glyph_flips, ts.glyph_hits, ts.glyph_misses,
           ts.layer_hits, ts.layer_misses,
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024));
}

// The last frame-rate window, for `$DIAG`: loops/s (the loop's cadence), frames drawn/s (motion: 0 at rest), the mean
// per-frame drawing time, and how stale the window is (the loop logs only while the screen is on).
void fig__perf_diag(void)
{
    double age = diag_stat_us ? (esp_timer_get_time() - diag_stat_us) / 1e6 : -1.0;
    printf("@OK perf loops=%.1f/s drawn=%.1f/s loop_ms=%.1f skipped=%d retained=%d screen=%s depth=%d window_ago=%.1fs%s\n",
           diag_loops_ps, diag_drawn_ps, diag_loop_ms, diag_skipped, diag_retained,
           diag_screen[0] ? diag_screen : "-", diag_depth, age, locked ? " (screen off)" : "");
}
// the lowest free internal RAM the board should see in use (Wi-Fi reconnects and a TLS handshake need what is left)
#define FIG_INTERNAL_FLOOR (30 * 1024)

#ifndef HOST
// heap: internal RAM now, its lowest and largest free block, DMA's, and the largest blocks in use (a 4–16 KB one is
// usually a task's stack; `info` and the 5 s stat line give the frame loop's). Internal RAM is the network's (Wi-Fi,
// TLS) and the panel's DMA bands; the frame loop warns when its lowest falls under FIG_INTERNAL_FLOOR.
#define HEAP_TOP 16
typedef struct { size_t n[HEAP_TOP]; int used, free; size_t usedBytes; } heap_top_t;
static bool heap_walk(walker_heap_into_t h, walker_block_info_t b, void *u)
{
    heap_top_t *t = u;
    if (!b.used) { t->free++; return true; }
    t->used++; t->usedBytes += b.size;
    if (b.size <= t->n[HEAP_TOP - 1]) return true;
    int i = HEAP_TOP - 1;
    while (i > 0 && t->n[i - 1] < b.size) { t->n[i] = t->n[i - 1]; i--; }
    t->n[i] = b.size;
    return true;
}
static void cmd_heap(const char *a, const char *b)
{
    heap_top_t t = { 0 };
    heap_caps_walk(MALLOC_CAP_INTERNAL, heap_walk, &t);      // (no printing inside: the walk holds the heap's lock)
    printf("@OK heap internal free %u lowest %u largest %u; DMA free %u largest %u; %d blocks in use (%u bytes), %d free;"
           " largest in use:", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL), t.used, (unsigned)t.usedBytes, t.free);
    for (int i = 0; i < HEAP_TOP && t.n[i]; i++) printf(" %u", (unsigned)t.n[i]);
    printf("\n");
}
#endif
static void cmd_open(const char *a, const char *b)
{
    for (int i = 0; a && i < napps; i++)
        if (!strcmp(apps[i]->id, a) && apps[i]->on_open) { devApp = apps[i]; devReq = 1; printf("@OK open %s\n", a); return; }
    printf("@ERR open: no app %s\n", a ? a : "");
}

// saver: 立即以屏保模式打开机器人 app(免等 5 分钟静置),供串口/模拟器验证
static void cmd_saver(const char *a, const char *b)
{
    (void)a; (void)b;
    saverPending = true;
    fig__app_request_open("robot");
    printf("@OK saver\n");
}

void fig__app_request_open(const char *id)
{
    bool found = false;
    for (int i = 0; id && i < napps; i++)
        if (!strcmp(apps[i]->id, id) && apps[i]->on_open) {
            devApp = apps[i]; devReq = 1; found = true; break;
        }
    printf("@DBG app_open_req id=%s found=%d apps=%d\n", id ? id : "(null)", (int)found, napps);
}

void fig__app_request_close(const char *id)
{
    bool found = false;
    for (int i = 0; id && i < napps; i++)
        if (!strcmp(apps[i]->id, id)) { devApp = apps[i]; devReq = 7; found = true; break; }
    printf("@DBG app_close_req id=%s found=%d apps=%d\n", id ? id : "(null)", (int)found, napps);
}
static void cmd_home(const char *a, const char *b) { devReq = 2; printf("@OK home\n"); }
static void cmd_tour(const char *a, const char *b) { devReq = 3; printf("@OK tour\n"); }
// lock: the screen off at once, from the console (tests and measuring)
static void cmd_lock(const char *a, const char *b) { devReq = 6; printf("@OK lock\n"); }
// trace on|off: every touch sample, its owner and the progress, as "@T" lines (nav.h)
static void cmd_trace(const char *a, const char *b) { nav_trace = a && !strcmp(a, "on"); printf("@OK trace %s\n", nav_trace ? "on" : "off"); }
// inputlog on|off: detailed "@I" GPIO debounce / button / consumer / wake lines (serial only, never BLE)
static void cmd_inputlog(const char *a, const char *b)
{
    (void)b;
    fig_input_log = a && !strcmp(a, "on");
    printf("@OK inputlog %s\n", fig_input_log ? "on" : "off");
}
// notify APP TITLE|TEXT (a test notification from that app; spaces as '_' since the console splits on them)
static char devNote[96];
static void cmd_notify(const char *a, const char *b)
{
    for (int i = 0; a && i < napps; i++)
        if (!strcmp(apps[i]->id, a)) {
            snprintf(devNote, sizeof devNote, "%s", b ? b : "Test");
            for (char *c = devNote; *c; c++) if (*c == '_') *c = ' ';
            devApp = apps[i]; devReq = 4; printf("@OK notify %s\n", a); return;
        }
    printf("@ERR notify: no app %s\n", a ? a : "");
}

// face md|bd|co|cd (that face, at once) | picker | edit | leave | reload | app ID (that app as the face) | off (a face again)
static char devFace[32];
static void cmd_face(const char *a, const char *b)
{
    snprintf(devFace, sizeof devFace, "%s%s%s", a ? a : "", b ? " " : "", b ? b : "");
    devReq = 5; printf("@OK face %s\n", devFace);
}
void fig__face_command(const char *s)
{
    extern void fig__face_set(const char *code);
    char w[16] = "", arg[24] = "";
    sscanf(s, "%15s %23s", w, arg);
    if (!strcmp(w, "picker")) fig__face_change();
    else if (!strcmp(w, "edit")) { fig_nav_jump(NULL); fig__home_reset(); fig__face_picker(); fig__face_edge_tap(); }
    else if (!strcmp(w, "leave")) fig__face_leave();
    else if (!strcmp(w, "reload")) fig__face_reload();          // after a "set fc.…" from the console
    else if (!strcmp(w, "app")) { for (int i = 0; i < napps; i++) if (!strcmp(apps[i]->id, arg)) fig_face_app_set(apps[i], true); }
    else if (!strcmp(w, "off")) { const fig_app_t *fa = fig_face_app(); if (fa) fig_face_app_set(fa, false); }
    else fig__face_set(w);
}

static void dev_requests(double tn)
{
    int r = devReq;
    if (!r) return;
    devReq = 0;
    printf("@DBG devReq r=%d app=%s\n", r, devApp ? devApp->id : "(null)");
    if (r == 6) { lock(tn, false); return; }
    if (r == 7) {
        const fig_app_t *fg = fig_app_foreground();
        if (devApp && fg == devApp) {
            printf("@DBG app_close_call id=%s depth=%d\n", devApp->id, fig_nav_depth());
            fig_dialogs_close_now();
            fig_nav_back();
            printf("@DBG app_close_done depth=%d top=%s\n", fig_nav_depth(),
                   fig_nav_top() && fig_nav_top()->name ? fig_nav_top()->name : "(null)");
        } else {
            printf("@DBG app_close_skip fg=%s\n", fg && fg->id ? fg->id : "(null)");
        }
        return;
    }
    wake(tn);
    if (r == 5) { fig__face_command(devFace); return; }
    if (r == 4) {
        char *bar = strchr(devNote, '|');
        if (bar) *bar = 0;
        fig_notify(devApp, devNote, bar ? bar + 1 : "", NULL, NULL);
        return;
    }
    fig_dialogs_close_now();
    fig_nav_jump(NULL);
    fig__home_reset();
    if (r == 1 && devApp && fig_nav_root() != devApp->face_screen) {
        printf("@DBG app_open_call id=%s root=%d face=%d\n", devApp->id,
               (int)(fig_nav_root() != NULL), (int)(devApp->face_screen != NULL));
        const void *b = fig__blame_push(devApp); devApp->on_open(); fig__blame_pop(b);
        printf("@DBG app_open_done depth=%d top=%s\n", fig_nav_depth(),
               fig_nav_top() && fig_nav_top()->name ? fig_nav_top()->name : "(null)");
    } else if (r == 1) {
        printf("@DBG app_open_skip app=%s\n", devApp ? devApp->id : "(null)");
    }
    if (r == 3) fig_tour_start();
}

// ----- the frame -----

static void draw_all(void)
{
    fig_xf_t pf;
    float pa, pt;
    fig_dialog_parent(&pf, &pa, &pt);
    const char *lead = NULL;
    float tta = nav_draw(&pf, pa * fig__menu_parent_alpha(), &lead);
    extern void nav_prof_add(const char *what, int64_t t0);
    int64_t tc = esp_timer_get_time();
    fig__menu_draw();                            // an app menu's sheet, over its screen
    fig_dialog_draw();
    fig_xf_t tf;
    tta *= nav_time_xf(&tf);                     // ScrollAway: it rises, shrinks and fades as the content scrolls
    tta *= fig__menu_time_alpha();               // a menu's sheet coming down over it
    if (tta * pt > 0.004f) {
        const fig_screen_t *top = fig_nav_top();
        fig__set_theme(nav_theme_of(top));
        float beside, from = nav_time_from(&beside);              // beside the top bar's button (no lead there), or centred
        fig_time_text_at(&tf, tta * pt, beside > 0.5f ? NULL : lead, from, beside);
        fig__set_theme(NULL);
    }
    if (fig_notify_showing()) fig_notify_draw();
    if (fig_tour_on()) fig_tour_draw();
    fig_call_draw();                             // PLAN-029: incoming call over everything else
    voiceDraw();                                 // PLAN-019: speech result capsule, over notifications
    fig__mic_draw();                             // the live-mic indicator, over everything (fig_perm.h)
    if (screenLock) {                            // the lock badge at 12 o'clock, over every layer (the 童锁)
        fig_xf_t f = { .k = 1 };
        const fig_theme_t *th = fig_theme();
        fig_rrect(&f, 233 - 26 + 10, 10, 32, 32, 16, th->onPrimary, 1);
        fig_icon(&f, FIG_ICON_LOCK, 233, 26, 22, th->onSurfaceVariant, 1);
    }
    fig_power_draw();                            // PLAN-035: shutdown / restart transition over everything else
    nav_prof_add("over", tc);                    // (the slow-frame log: menus, dialogs, TimeText, the card, the mic)
}

static bool skippedLast;              // the last frame drew nothing (the pacing waits one refresh, not k)
int fig__retained_frames;             // frames that redrew only a screen's moving part (the frame log)

// Temporary frame-phase profiler: the slow-frame log already shows the screen's own time (nav_prof); this adds where
// the rest of drawing went (the unchanged-frame probe, the still-only probe, the retained region passes). Log only.
#define OS_PROF 1024
extern char *nav_prof;                          // nav.c: this pass's screen timings (reset by every nav_draw)
char *os_prof;
static void os_prof_add(const char *what, int64_t t0)
{
    if (!os_prof) os_prof = heap_caps_calloc(1, OS_PROF, MALLOC_CAP_SPIRAM);
    if (!os_prof) return;
    size_t n = strlen(os_prof);
    if (n < OS_PROF - 24)
        snprintf(os_prof + n, OS_PROF - n, "%s %.1f; ", what, (esp_timer_get_time() - t0) / 1000.0f);
}

/// The top screen's moving part, when only it may be drawn: the screen on top and still, nothing over it (a dialog, a
/// menu or its sheet, a notification card, the tour), drawn at rest (no dialog's transform).
static bool moving_part_now(int box[4]);
/// The same, as the screen's boxes (.moving_boxes; a tool blind's and .moving_box's: one): how many (0: not now).
static int moving_parts_now(int b[][4], int max)
{
    extern int fig__nav_moving_boxes(int b[][4], int max);
    int one[4];
    if (fig_menu_up() || !fig_nav_top()->moving_boxes) return moving_part_now(one) ? (memcpy(b[0], one, sizeof one), 1) : 0;
    if (fig_notify_showing() || fig_tour_on() || fig__menu_parent_alpha() < 1) return 0;
    fig_xf_t pf; float pa, pt;
    fig_dialog_parent(&pf, &pa, &pt);
    if (pf.k != 1 || pf.tx != 0 || pf.ty != 0 || pa < 1 || pt < 1) return 0;
    int n = fig__nav_moving_boxes(b, max), k = 0;
    for (int i = 0; i < n; i++) if (b[i][0] < b[i][2] && b[i][1] < b[i][3]) { if (k != i) memcpy(b[k], b[i], sizeof b[i]); k++; }
    return k;
}

static bool moving_part_now(int box[4])
{
    if (fig_menu_up()) {                                    // a tool blind open and still: its moving part (API 1.14)
        if (!fig__menu_moving_box(box) || fig_notify_showing() || fig_tour_on() || fig_dialog_any()) return false;
        return box[0] < box[2] && box[1] < box[3];
    }
    if (!fig__nav_moving_box(box)) return false;
    if (fig_notify_showing() || fig_tour_on() || fig_menu_up() || fig__menu_parent_alpha() < 1) return false;   // (the mic's indicator is still: it doesn't stop it)
    fig_xf_t pf; float pa, pt;
    fig_dialog_parent(&pf, &pa, &pt);
    if (pf.k != 1 || pf.tx != 0 || pf.ty != 0 || pa < 1 || pt < 1) return false;
    return box[0] < box[2] && box[1] < box[3];
}

/// With the screen off: whether an app's on_frame runs now (it has an ongoing activity, once a second; or the time it
/// asked for with fig_wake_at has come).
static bool background_due(int i, double fn)
{
    if (wakeAt[i] >= 0 && fn >= wakeAt[i]) return true;
    bool has = false;
    fig_ongoing_progress(apps[i], &has);
    return has && fn - bgLast[i] >= 0.98;
}



static void frame(float dt, double tn)
{
    if (os_prof) os_prof[0] = 0;
    { extern void fig__nav_deferred(void); fig__nav_deferred(); }   // screen changes other tasks asked for (nav.c: logged)
    bool pwAnim = fig_power_anim_up();                // PLAN-035: shutdown / restart transition swallows all input
    int tpx = 0, tpy = 0;
    bool on = pwAnim || lockedButtonsOnly ? false : board_touch(&tpx, &tpy);  // (active screen off: touch disabled)
    if (on) { tpx -= gfx_shift_x(); tpy -= gfx_shift_y(); }   // the panel shows the frame shifted (gfx_shift_set)
#if GFX_SCALED
    // the panel's pixel to the 466 reference space every screen reads touches in (fig_gfx.h): its centre, mapped
    float px = gfx_ref(tpx + 0.5f) - 0.5f, py = gfx_ref(tpy + 0.5f) - 0.5f;
#else
    int px = tpx, py = tpy;
#endif
    touchOn = on;
    if (locked && !lockedButtonsOnly) {  // a touch turns it on and is used up (after a no-touch sample since locking)
        if (!on) touchClear = true;
        else if (touchClear && !swallowTouch) { wake(tn); swallowTouch = true; }
    }
    if (swallowTouch) { if (!on) swallowTouch = false; on = false; }
    static bool was_on, was_on_led;
    bool edge = on != was_on || board_top() != top.was || board_bottom() != bot.was;   // input changed: draw for real
    if (on && !was_on) { extern volatile int64_t gfx_mark_t0; gfx_mark_t0 = esp_timer_get_time(); }   // touch-to-photon: this frame's send is timed
    was_on = on;
    phase = "input";
    bool taken = pwAnim || locked || screenLock || fig_call_touch(on, px, py) || fig_tour_touch(on, px, py) || fig_notify_touch(on, px, py) || fig_dialog_touch(on, px, py, tn) ||
                 fig__menu_touch(on, px, py, tn);
    if (taken && !locked) fig_nav_touch_cancel();                       // a layer over the screens took the finger: its gesture ends
    if (!taken) {
        float hx, hy;
        if (fig_tour_handover(&hx, &hy)) nav_touch(true, hx, hy, tn - 1.0 / 30);   // where the finger went down
        nav_touch(on, px, py, tn);
    }
    if (!pwAnim) buttons(tn);
    // the knob (fig_hw.h): a turn with the screen off turns it on and is used up; else to whoever takes it (rotary.c)
    int detents = pwAnim ? 0 : board_knob_take();
    if (detents && locked && !lockedButtonsOnly) { wake(tn); detents = 0; }
    { extern void fig__rotary_input(int d); if (!locked) fig__rotary_input(detents); }
    if (!pwAnim && ((on && !was_on_led) || (board_top() && !top.was) || detents)) { extern void fig__leds_input(void); fig__leds_input(); }
    { extern void fig__touch_finger(bool on); fig__touch_finger(on && !taken); }   // (a pager's light: rotary.c)
    was_on_led = on;
    if (!pwAnim) screen_timer(tn, on || board_top() || board_bottom() || detents || screenLock);   // a lock keeps the display lit
    // 机器人表情屏保:停留在时钟表盘且配置时间无输入,自动打开机器人 app(随机表情 8 秒后自行返回)
    int saverSec = fig_robot_saver_after();
    if (!pwAnim && saverSec > 0 && !locked && !screenLock && !saverPending && !fig_dialog_any() && !fig_tour_on() &&
        fig_nav_depth() == 1 && is_home(fig_nav_top()) && tn - lastInput >= saverSec) {
        for (int i = 0; i < napps; i++) if (!strcmp(apps[i]->id, "robot")) {
            saverPending = true;
            fig__app_request_open("robot");
            break;
        }
    }
    if (!pwAnim) dev_requests(tn);
    if (lockButtonsReq || lockReq) {
        bool buttonsOnly = lockButtonsReq;
        lockButtonsReq = false; lockReq = false;
        lock(tn, buttonsOnly);
    }
    fig_power_step();
    phase = "services";
    { extern void fig__clock_step(void); fig__clock_step(); }   // the last known time (sys/clock.c)
    fig__imu_frame(fig_now());                     // the IMU's readings for the apps that started it (imu.h)
    fig__wasm_frame();                             // installs and removals asked for on the console (sys/wasm_apps.c)
    fig__mic_frame();                              // the mic only for the app in front (fig_perm.h)
    voiceStep(dt);                                 // PLAN-019: drain speech queue, capsule timing, business (core0)
    phase = "apps";
    double fn = fig_now();
    bool poked = console_poked;                          // (a console command: every app once, also with the screen off)
    console_poked = false;
    for (int i = 0; i < napps; i++) {
        extern void recovery_crash_hook(const fig_app_t *app, bool in_start);
        if (!apps[i]->on_frame) { if (!locked) { const void *b = fig__blame_push(apps[i]); recovery_crash_hook(apps[i], false); fig__blame_pop(b); } continue; }
        if (locked && !poked && !background_due(i, fn)) continue;   // the screen off: only what's due (API 1.17)
        if (locked) bgLast[i] = (float)fn;
        if (wakeAt[i] >= 0 && fn >= wakeAt[i]) wakeAt[i] = -1;   // used up
        const void *b = fig__blame_push(apps[i]);       // a crash in here is the app's (recovery.h)
        recovery_crash_hook(apps[i], false);            // (the console's `crash app ID` test)
        apps[i]->on_frame(locked && dt > 0.1f ? 0.1f : dt);
        fig__blame_pop(b);
    }
    phase = "step";
    { extern void fig__rotary_step_begin(void); fig__rotary_step_begin(); }   // what steps now offers itself to the knob
    if (fig_call_up() && locked && !screenLock) wake(tn);   // PLAN-029: an important call wakes the screen
    nav_step(dt);
    fig__menu_step(dt);
    fig_dialog_step(dt);
    fig_notify_step(dt);
    fig_call_step(dt);
    fig_tour_step(dt);
    if (wokeAt >= 0 && tn - wokeAt > 0.15) { gfx_invalidate(); wokeAt = -1; }
    skippedLast = false;
    { extern void fig__leds_step(float dt); fig__leds_step(locked && dt > 0.1f ? 0.1f : dt); }   // the lights (leds.c)
    if (locked) { gfx_skip(); skippedLast = true; return; }   // nothing drawn or sent while the screen is off
    // unchanged frames: when the last frame drawn was the one before it again, draw this one as a probe first (only the
    // hash of what it would draw); the same as the panel shows: nothing is drawn or sent (gfx.h)
    if (!edge && gfx_probe_worth()) {
        int64_t t0 = esp_timer_get_time();
        phase = "probe";
        gfx_probe_begin();
        draw_all();
        bool same = gfx_probe_end();
        os_prof_add("probe", t0);
        if (same) { gfx_skip(); skippedLast = true; return; }
    }
    // a screen's moving part (API 1.9, nav.h draw_moving): when nothing but it changed since the last frame (the frame
    // without it hashes the same), only its box now and last frame's are drawn and sent; the panel keeps the rest
    // (several boxes, .moving_boxes: each redrawn and sent as its own small frame, the last frame's boxes with them)
    int mb[FIG_MOVING_MAX][4];
    static int (*lastBox)[4], nLast;                 // [FIG_MOVING_MAX] (PSRAM: statics are internal RAM)
    if (!lastBox) lastBox = heap_caps_calloc(FIG_MOVING_MAX, sizeof *lastBox, MALLOC_CAP_SPIRAM);
    static uint32_t stillHash;
    static bool stillValid;
    int nb = lastBox ? moving_parts_now(mb, FIG_MOVING_MAX) : 0;   // (no room for the table: whole frames)
    bool part = nb > 0;
    bool retained = false;
    if (part) {
        int64_t t0 = esp_timer_get_time();
        phase = "probe (still part)";
        gfx_probe_begin();
        fig__nav_still_only = true;
        draw_all();
        fig__nav_still_only = false;
        bool dirty;
        uint32_t h = gfx_probe_hash(&dirty);
        os_prof_add("still", t0);
        retained = stillValid && !dirty && h == stillHash && gfx_retain_ok();
        stillHash = h; stillValid = !dirty;
    } else stillValid = false;
    if (retained) {
        // the regions to send: each box now, each box last frame (where a part was), padded for antialiasing, and
        // any that touch merged (a pixel is drawn once a frame)
        int r[2 * FIG_MOVING_MAX][4], nr = 0, pad = 2;
        for (int i = 0; i < nb; i++) { r[nr][0] = mb[i][0] - pad; r[nr][1] = mb[i][1] - pad; r[nr][2] = mb[i][2] + pad; r[nr][3] = mb[i][3] + pad; nr++; }
        for (int i = 0; i < nLast; i++) { r[nr][0] = lastBox[i][0] - pad; r[nr][1] = lastBox[i][1] - pad; r[nr][2] = lastBox[i][2] + pad; r[nr][3] = lastBox[i][3] + pad; nr++; }
        for (bool merged = true; merged;) {
            merged = false;
            for (int i = 0; i < nr && !merged; i++)
                for (int j = i + 1; j < nr && !merged; j++)
                    if (r[i][0] <= r[j][2] + 24 && r[j][0] <= r[i][2] + 24 && r[i][1] <= r[j][3] + 24 && r[j][1] <= r[i][3] + 24) {
                        if (r[j][0] < r[i][0]) r[i][0] = r[j][0];
                        if (r[j][1] < r[i][1]) r[i][1] = r[j][1];
                        if (r[j][2] > r[i][2]) r[i][2] = r[j][2];
                        if (r[j][3] > r[i][3]) r[i][3] = r[j][3];
                        memcpy(r[j], r[--nr], sizeof r[j]);
                        merged = true;
                    }
        }
        // at most 3 (each costs a pass of the drawing): the pair whose union adds the least area merges, until 3
        while (nr > 3) {
            int bi = 0, bj = 1; long best = -1;
            for (int i = 0; i < nr; i++) for (int j = i + 1; j < nr; j++) {
                int x0 = r[i][0] < r[j][0] ? r[i][0] : r[j][0], y0 = r[i][1] < r[j][1] ? r[i][1] : r[j][1];
                int x1 = r[i][2] > r[j][2] ? r[i][2] : r[j][2], y1 = r[i][3] > r[j][3] ? r[i][3] : r[j][3];
                long add = (long)(x1 - x0) * (y1 - y0) - (long)(r[i][2] - r[i][0]) * (r[i][3] - r[i][1]) - (long)(r[j][2] - r[j][0]) * (r[j][3] - r[j][1]);
                if (best < 0 || add < best) { best = add; bi = i; bj = j; }
            }
            if (r[bj][0] < r[bi][0]) r[bi][0] = r[bj][0];
            if (r[bj][1] < r[bi][1]) r[bi][1] = r[bj][1];
            if (r[bj][2] > r[bi][2]) r[bi][2] = r[bj][2];
            if (r[bj][3] > r[bi][3]) r[bi][3] = r[bj][3];
            memcpy(r[bj], r[--nr], sizeof r[bj]);
        }
        memcpy(lastBox, mb, sizeof mb[0] * nb); nLast = nb;
        // one frame: each region drawn under its own clip, then sent region by region (the panel keeps the rest)
        int64_t t0 = esp_timer_get_time();
        phase = "begin (waiting for the frame to be sent)";
        gfx_begin();
        os_prof_add("begin", t0);
        phase = "draw";
        if (os_prof) {                                  // how many regions the merge/cap left us with
            size_t n = strlen(os_prof);
            if (n < OS_PROF - 16) snprintf(os_prof + n, OS_PROF - n, "nr%d ", nr);
        }
        static const char *rl[3] = { "r0", "r1", "r2" };
        int64_t t1 = esp_timer_get_time();
        for (int i = 0; i < nr; i++) {
            int64_t tri = esp_timer_get_time();
            gfx_frame_clip(r[i][0], r[i][1], r[i][2], r[i][3]);
            draw_all();
            gfx_frame_region();
            os_prof_add(i < 3 ? rl[i] : "rX", tri);
            if (i == 0 && os_prof) {               // r0 is the slow one: show its box and what its draw_all drew
                size_t n = strlen(os_prof);
                if (n < OS_PROF - 240)
                    snprintf(os_prof + n, OS_PROF - n, "[%d,%d,%d,%d] (%s) ", r[i][0], r[i][1], r[i][2], r[i][3],
                             nav_prof ? nav_prof : "");
            }
        }
        os_prof_add("regions", t1);
        gfx_retain(); fig__retained_frames++;
        phase = "end (queueing the frame)";
        gfx_end();
        return;
    }
    if (part) { memcpy(lastBox, mb, sizeof mb[0] * nb); nLast = nb; }
    int64_t tf = esp_timer_get_time();
    phase = "begin (waiting for the frame to be sent)";
    gfx_begin();
    phase = "draw";
    draw_all();
    os_prof_add("full", tf);
    phase = "end (queueing the frame)";
    gfx_end();
}

#ifndef HOST
// Frame pacing: the loop starts on the panel's refresh edges (board_te_*), every k-th one, so frames come at an even
// 59.4, 29.7 or 19.8 a second rather than whenever they're ready (an uneven cadence reads as judder even when the
// average is higher). k is the fewest periods that hold both this frame's own work and the sender's last send (they
// overlap: frame n+1 is drawn while n is sent). k goes up after two frames in a row overrun, and down after ten in a
// row would have fitted one period fewer (three since 2026-11-05); a single slow frame just starts on the next edge. Setting "fps" 30 caps it.
// Motion after a rest (frames skipped as unchanged) starts again from k = 2: the rate a heavy motion before the rest
// settled on (a screen transition's 3) is not this one's, and a short motion (a fling of the launcher's grid: 6–10
// frames) ends before ten fitting frames could bring it down (2026-10-17: 19.8 → 29.7 fps on a 24-entry grid fling).
static int pace_k = 2, pace_over, pace_fit, pace_kmin = 1;
static int pace_rest;                 // frames skipped in a row
static double pace_work_sum, pace_occ_sum; static int pace_frames, pace_khist[4];   // for the frame log
static uint32_t pace_n;
static bool pace(double t_start)
{
    extern volatile int64_t gfx_send_occ_us, gfx_begin_wait_us;
    extern volatile int gfx_te_mode;
    int P = board_te_period_us();
    if (!gfx_te_mode || P <= 0) return false;
    if (skippedLast) {                // nothing was drawn: the next refresh edge (input stays at 59.4 Hz), k untouched
        uint32_t n = board_te_count(NULL) + 1;
        if (!board_te_wait(1, n, 40)) return false;
        pace_n = n;
        if (++pace_rest == 6) { pace_k = pace_kmin > 2 ? pace_kmin : 2; pace_over = pace_fit = 0; }   // a rest (0.1 s)
        return true;
    }
    bool first = pace_rest > 0;       // the first frame of a motion (a layer's picture is taken there: heavy once)
    pace_rest = 0;
    double work = now() - t_start - gfx_begin_wait_us / 1e6;
    double need = fmax(work, gfx_send_occ_us / 1e6) + 0.0015;
    pace_work_sum += work; pace_occ_sum += gfx_send_occ_us / 1e6; pace_frames++;
    int k = (int)ceil(need / (P / 1e6));
    if (k < pace_kmin) k = pace_kmin;
    if (k > 3) k = 3;
    // down again after 3 frames that fit (it was 10: a 300 ms transition whose first two frames ran over stayed at 19.8 fps
    // to its end, the "sluggish" opening on the board, 2026-11-05)
    if (first) { }
    else if (k > pace_k) { pace_fit = 0; if (++pace_over >= 2) { pace_k = k; pace_over = 0; } }
    else if (k < pace_k) { pace_over = 0; if (++pace_fit >= 3) { pace_k--; pace_fit = 0; } }
    else pace_over = pace_fit = 0;
    uint32_t n = board_te_count(NULL), target = pace_n + pace_k;
    if ((int32_t)(target - n) <= 0) target = n + 1;   // late: the next edge
    if (!board_te_wait(1, target, 60)) return false;
    pace_n = target;
    pace_khist[pace_k]++;
    return true;
}
#endif

// ----- the screen off: the loop sleeps until something wakes it -----

/// When the loop has to run next with the screen off (fig_now seconds; INFINITY: only on an event).
static double next_due(double fn)
{
    double due = INFINITY;
    for (int i = 0; i < napps; i++) {
        if (!apps[i]->on_frame) continue;
        if (wakeAt[i] >= 0 && wakeAt[i] < due) due = wakeAt[i];
        bool has = false;
        fig_ongoing_progress(apps[i], &has);
        if (has && bgLast[i] + 1.0 < due) due = bgLast[i] + 1.0;
    }
    double log = pm_log_due() / 1e6 - t0;                      // the power log's minute (µs since boot → fig_now)
    if (log < due) due = log;
    if (fig_tour_on()) due = fmin(due, fn + 0.05);
    { extern bool fig__leds_busy(void); if (fig__leds_busy()) due = fmin(due, fn + 0.05); }   // the lights breathing or ringing              // the tour's lock step counts the time it's been off
    return due;
}

/// Wait with the screen off: until a button or a touch (GPIO wake sources), an event for the loop (pm_kick: the console)
/// or the next thing due. While something is held (a finger, a button) it polls every 30 ms.
static void sleep_locked(void)
{
    if (!pm_enabled()) { vTaskDelay(pdMS_TO_TICKS(30)); return; }   // "pm" "off": the buttons polled, as before
    double fn = fig_now(), due = next_due(fn);
    bool held = touchOn || swallowTouch || top.was || bot.was;
    // at least 20 ms: a due time that stays in the past (a bug somewhere) can't turn the loop into a spin
    int ms = isinf(due) ? -1 : (int)fmax(20, (due - fn) * 1000 + 1);
    if (held && (ms < 0 || ms > 30)) ms = 30;
    bool longWait = ms < 0 || ms > 2000;           // the task watchdog (3 s) is for a loop that's stuck, not asleep
    phase = "asleep (the screen off)";
    asleep = true;
    if (longWait) esp_task_wdt_delete(NULL);
    if (pm_wait(ms) && pm_woken_at()) edgeAt = pm_woken_at();
    if (longWait) esp_task_wdt_add(NULL);
    asleep = false;
}

// ----- the boot's own watch: the bottom button before the frame loop reads it (recovery_window) -----

static volatile bool bootPoll;
static double uptime_now(void) { return esp_timer_get_time() / 1e6; }
/// Its stack in PSRAM: it only reads a GPIO and counts (recovery_press asks; the boot's task restarts, never this one).
static void boot_poll(void *arg)
{
    bool was = board_bottom();
    while (bootPoll) {
        bool on = board_bottom();
        if (on && !was) recovery_press(uptime_now());
        was = on;
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    vTaskDelete(NULL);
}

static void wdt_feed(void) { esp_task_wdt_reset(); }

#ifdef HOST
// where the frame loop is, for the host's watchdog (tools/host/src/rtos.c): the phase, the app whose callback runs, the screen
static const char *loop_where(void)
{
    static char w[160];
    extern const char *fig__blamed_id(void);
    const char *app = fig__blamed_id();
    snprintf(w, sizeof w, "%s%s%s, screen %s", (const char *)phase, app ? ", app " : "", app ? app : "",
             fig_nav_depth() ? fig_nav_top()->name : "-");
    return w;
}
#endif

// PLAN-023 开屏图: the panel is up and bright inside board_init (display_new + board_brightness), and the panel
// keeps what was last sent (its GRAM holds through the slow stages). So the logo goes on right after board+gfx,
// before the voice model load and BLE that are the boot's long pole, and sits on the glass until nav_init's
// first frame replaces it (held there at least 5 s below). The image is 466×466 RGB888 (tools/gen_splash.py
// from res/logo.png), linked in by EMBED_FILES; no RAM beyond the frame that already exists: it is copied
// straight into the PSRAM frame and sent through the normal bands (they park only at gfx_boot_park_bands
// below, after this has waited idle). CrowPanel (16 MiB, 240 px) neither embeds the file nor draws it.
#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)
extern const uint8_t boot_splash_bin[] asm("_binary_boot_splash_bin_start");
static int64_t bootSplashAt;                       // when the logo went up; 0: not shown
static void show_boot_splash(void)
{
    int64_t t = esp_timer_get_time();
    gfx_begin();                                        // fresh frame: fb cleared, dirty tracking reset
    // PLAN-023A: a splash the phone uploaded (BLE bulk type=7, its figstore slot) wins; the linked-in logo is the
    // fallback. One read pass into the frame, ~40 ms of flash time (fig_userbg.c), the watchdog fed inside it.
    extern bool fig__usersplash_load(uint8_t *dst);
    bool user = fig__usersplash_load(gfx_rgb());
    if (!user) memcpy(gfx_rgb(), boot_splash_bin, (size_t)FIG_W * FIG_H * 3);   // flash XIP → PSRAM frame
    int64_t tc = esp_timer_get_time();
    gfx_touch(0, 0, FIG_W, FIG_H);
    gfx_end();                                          // the sender converts to RGB565 and streams the bands
    if (!gfx_wait_idle(1000)) ESP_LOGW(TAG, "boot splash: send did not finish");   // must be off the bands before they park
    bootSplashAt = esp_timer_get_time();
    ESP_LOGI(TAG, "boot splash up at %lld ms (%s, copy %lld, send %lld)", (long long)(bootSplashAt / 1000),
             user ? "user" : "built-in", (long long)((tc - t) / 1000), (long long)((bootSplashAt - tc) / 1000));
}
/// Keeps nav_init (the first frame that covers the logo) until ms after it went up. Usual boots never wait
/// here: the voice model load and BLE already take longer than the hold. Fed like any long boot wait.
static void hold_boot_splash(int ms)
{
    if (!bootSplashAt) return;
    int64_t until = bootSplashAt + (int64_t)ms * 1000;
    while (esp_timer_get_time() < until) { esp_task_wdt_reset(); recovery_poll(); vTaskDelay(pdMS_TO_TICKS(50)); }
}
#endif

void fig_run(void)
{
    { extern void fig__loop_task_set(void); fig__loop_task_set(); }   // screens change only on this task (nav.c)
#ifdef HOST
    { extern void host_wdt_where(const char *(*)(void)); host_wdt_where(loop_where); }
#endif
    board_pmu_guard();                               // first of all: holding the top button 10 s turns it off, whatever hangs next
    { extern void recovery_freeze_test(void); recovery_freeze_test(); }   // (the console's `crash freeze`)
    vTaskPrioritySet(NULL, 3);                       // the frame loop: under the network's short bursts (4), over idle work
    // watched from here (3 s): the boot's stages, then every app's on_start, then the frame loop. A hang anywhere is a
    // task-watchdog reset, blamed on the app whose callback it was in (recovery.h)
    esp_task_wdt_add(NULL);
    logring_init();                                  // every log line, redacted, in a ring (`logs`, Link's sys/logs)
    console_start();
    phase = "boot: recovery";
    recovery_early();                                // why it restarted, the fault streak, quarantine, safe mode (recovery.h)
    esp_task_wdt_reset();
#ifndef HOST
    bootPoll = true;
    xTaskCreatePinnedToCoreWithCaps(boot_poll, "bootbtn", 2048, NULL, 6, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM);
#endif
    phase = "boot: settings";
    if (!settings_init()) recovery_settings_failed(settings_failure());   // never erased: safe mode, defaults (recovery.h)
    apps_filter();
    bool minimal = fig_safe_mode() || fig_resetting();
    // its stack in PSRAM (it only sleeps and logs; it never runs while the cache is off): 3 KB of internal RAM back
    xTaskCreatePinnedToCoreWithCaps(heartbeat, "beat", 3072, NULL, 10, NULL, tskNO_AFFINITY, MALLOC_CAP_SPIRAM);
    char b[16];
    if (settings_get("seed", b, sizeof b)) { unsigned v; if (sscanf(b, "%x", &v) == 1) systemSeed = v; }
    SemaphoreHandle_t up = xSemaphoreCreateBinary();
    ESP_LOGI(TAG, "internal RAM free %u, largest block %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    BaseType_t ok = xTaskCreatePinnedToCore(setup_on_core1, "setup", 8192, up, 5, NULL, 1);
    if (ok != pdPASS) ESP_LOGE(TAG, "no setup task (%d)", (int)ok);
    // the board's set-up on core 1: waited for in steps, the watchdog fed for up to 10 s (then let to fire: stuck)
    phase = "boot: the board";
    bool boardUp = false;
    for (int i = 0; i < 40 && !boardUp; i++) {
        boardUp = xSemaphoreTake(up, pdMS_TO_TICKS(250)) == pdTRUE;
        esp_task_wdt_reset();
        recovery_poll();
    }
    if (!boardUp) xSemaphoreTake(up, portMAX_DELAY);   // (unfed from here: stuck past 10 s, the watchdog restarts it)
    vSemaphoreDelete(up);
    esp_task_wdt_reset();
    recovery_poll();
    boot_mem_probe("after board+gfx (bands allocated)");
#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)
    show_boot_splash();          // PLAN-023: the logo on the glass before the slow stages (voice, BLE) below
    esp_task_wdt_reset();
#endif
    { extern void fig__weather_init(void); fig__weather_init(); }   // PLAN-014: RAM weather snapshot + `weather` command
    { extern void fig__cruise_init(void); fig__cruise_init(); }     // PLAN-015: RAM cruise snapshot + `cruise` command
    { extern void fig__guidance_init(void); fig__guidance_init(); } // PLAN-025: RAM navigation-guidance snapshot + `guidance` command
    { extern void fig__userbg_init(void); fig__userbg_init(); }     // PLAN-015: load the uploaded cruise background
    phase = "boot: power and sound";
    pm_init();                                       // the power service: held awake while the screen is on (pm.h)
    audio_init();                                    // creates outLock/mic state the voice stream needs
    phase = "boot: speech";
#ifndef HOST
    { extern void gfx_boot_park_bands(void); gfx_boot_park_bands(); }   // PLAN-020 2c: hand the panel's ~15 KB internal DMA back for the model-load window
#endif
    boot_mem_probe("before voice (bands parked)");
    voiceInit();                                     // PLAN-020 2c: the model-load DMA transient runs here while the heap is near-empty and the BLE controller is NOT yet resident
#ifndef HOST
    { extern void gfx_boot_resume_bands(void); gfx_boot_resume_bands(); }   // take the bands straight back; the first frame goes out from nav_init below
#endif
    boot_mem_probe("after voice (bands back)");
#ifndef HOST
    phase = "boot: bluetooth";
    // PLAN-020 2c (boot stagger, not lazy): the voice model-load peak (esp-sr reads flash through an internal-DMA
    // bounce) is ~49 KB and was bottoming intDMA to 6 KB once it stacked on the BLE controller's ~38 KB resident
    // block. fig_bt.h prefers the controller first ("before the display and audio DMA users") so it lands a
    // contiguous block, but voiceInit does not need BLE and the block is still free after the transient settles,
    // so voice now runs first while the heap is near-empty and the controller is inited after it. VERIFY on device
    // that BLE still comes up (watch for a fig_bt init failure / no advertising).
    { extern void fig_bt_init(void); fig_bt_init(); }
#endif
    boot_mem_probe("after BLE controller");
    esp_task_wdt_reset();
    fig_device_apply();
    audio_tone();                                    // a chime at start: the speaker works
    esp_task_wdt_reset();
#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)
    hold_boot_splash(5000);      // PLAN-023: the logo stays at least 5 s (voice+BLE usually already did that)
#endif
    extern const fig_screen_t FIG_SCREEN_SAFE, FIG_SCREEN_RESETTING;
    nav_init(fig_resetting() ? &FIG_SCREEN_RESETTING : fig_safe_mode() ? &FIG_SCREEN_SAFE : &FIG_SCREEN_FACE);
    boot_mem_probe("after nav_init (first frame up)");
    { extern void hwinfo_init(void); hwinfo_init(); }   // flash, i2c, rtc, flashbench (design/os/foundation.md)
    fig_console_add("info", cmd_info);
    fig_console_add("textmem", cmd_textmem);
    fig_console_add("open", cmd_open);
    fig_console_add("saver", cmd_saver);
    fig_console_add("home", cmd_home);
    fig_console_add("tour", cmd_tour);
    fig_console_add("lock", cmd_lock);
    fig_console_add("trace", cmd_trace);
    fig_console_add("inputlog", cmd_inputlog);
    fig_console_add("notify", cmd_notify);
    fig_console_add("face", cmd_face);
#if !defined(HOST) && !defined(FIG_BOARD_CROWPANEL)
    fig_console_add("voice", voiceConsole);          // PLAN-019: read-only speech diagnostics
#endif
    { extern void fig__clock_init(void); fig__clock_init(); }   // the time: its zone, a restart's, `clock` and `time` (sys/clock.c)
#ifndef HOST
    fig_console_add("heap", cmd_heap);
#endif
    fig__imu_init();
    esp_task_wdt_reset();
    // the manual recovery window: the boot's presses so far, and (after a fault) 2 s for them before any app runs
    recovery_window(uptime_now, NULL);               // (the boot's poll task counts the presses; it runs until the loop)
    if (!minimal) {
        phase = "boot: the store";
        fstore_set_tick(wdt_feed);                   // (a full store's open: a second or so, fed as it goes)
        fig__store();                                // the apps' store opened now, before the apps run
        esp_task_wdt_reset();
        // apps that need a part this board hasn't (fig_app_t.needs: Level and Tilt Maze need the motion sensor) are
        // left out here, before anything of theirs runs
        for (int i = 0; i < napps;) {
            if (!apps[i]->needs || fig_has(apps[i]->needs)) { i++; continue; }
            ESP_LOGI(TAG, "%s needs a part this board hasn't (0x%lx): left out", apps[i]->id, (unsigned long)apps[i]->needs);
            for (int k = i; k + 1 < napps; k++) { apps[k] = apps[k + 1]; wakeAt[k] = wakeAt[k + 1]; }
            napps--;
        }
        phase = "boot: installed apps";
        fig__wasm_boot();                            // the installed apps join the list (sys/wasm_apps.c)
        esp_task_wdt_reset();
        phase = "boot: the apps' on_start";
        extern void recovery_crash_hook(const fig_app_t *app, bool in_start);
        for (int i = 0; i < napps; i++) {            // each watched on its own: 3 s, blamed on it
            esp_task_wdt_reset();
            const void *b = fig__blame_push(apps[i]);
            recovery_crash_hook(apps[i], true);      // (the console's `crash app ID [hang] start`)
            if (apps[i]->on_start) apps[i]->on_start();
            fig__blame_pop(b);
        }
        esp_task_wdt_reset();
        { extern void fig__face_boot(void); fig__face_boot(); }   // an app the user made the face: the root
        // the gesture tour, once, on the first start (Settings › Gestures starts it again)
        { char tv[4]; if (!settings_get("tour.done", tv, sizeof tv)) fig_tour_start(); }
        if (regError[0]) fig_notify(NULL, "有应用未能添加", regError, NULL, NULL);
    }
    ESP_LOGI(TAG, "internal RAM left %u, largest block %u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    ESP_LOGI(TAG, "up: %u KB PSRAM free, %d apps", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), napps);

#ifndef HOST
    { char fv[8] = ""; if (settings_get("fps", fv, sizeof fv) && atoi(fv) > 0 && atoi(fv) <= 30) pace_kmin = 2; }
#endif
#ifndef HOST
    bootPoll = false;                                // the frame loop reads the button from here
    vTaskDelay(pdMS_TO_TICKS(20));
#endif
    recovery_poll();
    esp_task_wdt_reset();                            // the frame loop is watched (since fig_run's start): stuck 3 s, a restart
    phase = "start";
    double last = now(), statT = last, drawSum = 0;
    t0 = last;
    int frames = 0;
    bool slept = false;
    // PLAN-046：BLE 泵每帧耗时统计（异常 >2 ms 单条打点，正常帧每 5 s 汇总）
    static int64_t diag_bt_sum_us = 0, diag_bt_max_us = 0;
    static int diag_bt_calls = 0;
    for (;;) {
        double t = now();
        float dt = t - last;
        if (slept && dt > 1.0f / 30) dt = 1.0f / 30;   // after a sleep with the screen off: one frame's step, not the sleep's
        last = t;
#ifndef HOST
        {
            extern void fig_bt_pump(void);
            int64_t b0 = esp_timer_get_time();
            fig_bt_pump();                              // BLE bytes are parsed here, never on the host task
            int64_t bus = esp_timer_get_time() - b0;
            if (bus > 2000) ESP_LOGI(TAG, "BT PUMP slow %.2f ms", bus / 1000.0f);
            diag_bt_sum_us += bus; diag_bt_calls++;
            if (bus > diag_bt_max_us) diag_bt_max_us = bus;
        }
        { extern void fig_bt_tick(void); fig_bt_tick(); }   // pairing alert + 60 s auth timeout, also on the loop task
#endif
        frame(dt, t);
        loops++;
        {   // a reset under way: a block of flash a frame (then a restart); 60 s healthy: the fault streak cleared
            extern void fig__reset_progress(float p);
            float rp = recovery_frame(t - t0);
            if (rp >= 0) { fig__reset_progress(rp); fig__screen_timer_reset(t); }   // (the screen stays on)
            else { fig__store_console(); if (locked) fig__store_idle(); }             // the store's garbage, while the screen is off (no recording then)
        }
        if (wakeEdge && !locked && !skippedLast) {      // the first frame after a wake is out: its latency, logged
            float ms = (esp_timer_get_time() - wakeEdge) / 1000.0f;
            ESP_LOGI(TAG, "wake: %.1f ms from the press or touch to the panel on, %.1f ms to the first frame queued", wakePanelMs, ms);
            pm_log('w', wakePanelMs, ms);
            wakeEdge = 0;
        }
        if (!locked && esp_timer_get_time() >= pm_log_due()) pm_log('m', 0, 0);
        drawSum += now() - t;
        frames++;
        if (console_want_shot && locked) wake(now());     // a screenshot turns the screen on (it can't come from a dark panel)
        if (console_want_shot) { console_want_shot = false; gfx_want_snap = true; }
        gfx_dump();                                  // sends the copy taken at the last gfx_end, if one was asked for
        if (console_want_rows[1] > 0) { gfx_dump_rows(console_want_rows[0], console_want_rows[1]); console_want_rows[1] = 0; }
        if (console_want_tone) { console_want_tone = false; audio_tone(); }
        esp_task_wdt_reset();
        if (t - statT > 5 && !locked) {                 // (the screen off: the power log's minutes instead, `power log`)
            ESP_LOGI(TAG, "%.1f loops/s, %.1f frames drawn/s (%d unchanged, skipped; %d only a moving part), loop %.1f ms, screen %s, depth %d%s",
                     frames / (t - statT), (frames - gfx_skipped) / (t - statT), gfx_skipped, fig__retained_frames, drawSum / frames * 1000,
                     fig_nav_top()->name, fig_nav_depth(), locked ? ", locked" : "");
            if (frames > 0) {                       // snapshot for `$DIAG` before the counters are reset (fig__perf_diag)
                diag_loops_ps = (float)(frames / (t - statT));
                diag_drawn_ps = (float)((frames - gfx_skipped) / (t - statT));
                diag_skipped = gfx_skipped; diag_retained = fig__retained_frames; diag_depth = fig_nav_depth();
                diag_loop_ms = (float)(drawSum / frames * 1000);
                snprintf(diag_screen, sizeof diag_screen, "%s", fig_nav_top()->name);
                diag_stat_us = esp_timer_get_time();
            }
            gfx_skipped = 0; fig__retained_frames = 0;
            extern volatile int64_t gfx_send_us, gfx_send_px; extern volatile int gfx_sends;
            if (gfx_sends) ESP_LOGI(TAG, "panel %d MHz: %d sends, %.1f ms each, %.0fk px each, %.1f ns/px", board_pclk_mhz, gfx_sends,
                                    gfx_send_us / 1000.0 / gfx_sends, gfx_send_px / 1000.0 / gfx_sends, gfx_send_px ? gfx_send_us * 1000.0 / gfx_send_px : 0);
            gfx_send_us = gfx_send_px = 0; gfx_sends = 0;
#ifndef HOST
            if (pace_frames) ESP_LOGI(TAG, "pacing: frames every 1/2/3 refreshes %d/%d/%d; work %.1f ms, send from its edge %.1f ms",
                                      pace_khist[1], pace_khist[2], pace_khist[3], pace_work_sum / pace_frames * 1000, pace_occ_sum / pace_frames * 1000);
            pace_work_sum = pace_occ_sum = 0; pace_frames = 0; memset(pace_khist, 0, sizeof pace_khist);
#endif
            gfx_log_stats();
            static size_t minInt = SIZE_MAX;
            size_t fi = heap_caps_get_free_size(MALLOC_CAP_INTERNAL), mi = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
            if (mi < minInt) {
                // each new low under the floor, once (`heap` on the console: who holds it)
                if (mi < FIG_INTERNAL_FLOOR)
                    ESP_LOGW(TAG, "internal RAM lowest %u: under the %u KB floor (Wi-Fi and TLS need it; `heap` lists the largest blocks)",
                             (unsigned)mi, FIG_INTERNAL_FLOOR / 1024);
                minInt = mi;
            }
            ESP_LOGI(TAG, "internal RAM free %u (lowest %u), DMA largest %u, PSRAM free %u KB, loop stack left %u", (unsigned)fi,
                     (unsigned)minInt, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned)uxTaskGetStackHighWaterMark(NULL));
            if (diag_bt_calls) ESP_LOGI(TAG, "BT PUMP stats: %d calls, %.2f ms avg, %.2f ms max",
                                        diag_bt_calls, diag_bt_sum_us / 1000.0f / diag_bt_calls, diag_bt_max_us / 1000.0f);
            diag_bt_sum_us = diag_bt_max_us = 0; diag_bt_calls = 0;
            statT = t; frames = 0; drawSum = 0;
        }
        slept = false;
        if (locked) {                                   // the screen off: asleep until something wakes the loop
            if (esp_timer_get_time() >= pm_log_due()) pm_log('m', 0, 0);
            sleep_locked();
            slept = true;
            continue;
        }
#ifndef HOST
        if (pace(t)) continue;
#else
        { extern bool host_pace(double t_start); if (host_pace(t)) continue; }   // (tools/host --pace: the board's refresh edges, modelled)
#endif
        // about 30 frames a second (the host harness's clock, and the board when the panel gives no refresh edges)
        double spent = now() - t;
#ifdef FIG_BOARD_CROWPANEL
        int wait = (int)((1.0 / 50 - spent) * 1000);   // (no refresh edges: 50 a second, the GC9A01's frame is 11.5 ms on the wire)
#else
        int wait = (int)((1.0 / 30 - spent) * 1000);
#endif
#ifdef HOST
        { extern int host_frame_ms; if (host_frame_ms) wait = host_frame_ms; }   // (a scenario's `frame-ms N`: a loop as slow as the board's)
#endif
        vTaskDelay(pdMS_TO_TICKS(wait > 1 ? wait : 1));
    }
}
