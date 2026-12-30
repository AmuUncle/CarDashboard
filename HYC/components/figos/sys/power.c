// The power menu (nav-model §1: the bottom button's hold): an AlertDialog with three buttons in its content block,
// Lock, Restart and Turn off (the Material icons), and Cancel as the EdgeButton at the bottom. Lock is the 童锁: it
// freezes the lit screen (touch and buttons ignored, a lock badge at 12 o'clock); a bottom hold clears it.
// Restart / Turn off first ask in a standard AlertDialog (确认重启？/ 确认关机？, ✕ Cancel goes back to the menu);
// its ✓ starts a 1.8 s full-screen transition (PLAN-035: black veil fading in, centre power/restart icon inside a
// progress ring, cn24 label, brightness easing down to dark), then esp_restart() or the AXP2101's power-off
// (board_power_off). Console `reboot` uses the same transition. Turned off, the board comes back with a press of the
// top (PWR) key.
#include <math.h>

#include "fig_os.h"
#include "fig_hw.h"
#include "fig_dialog.h"
#include "esp_system.h"
#include "figos.h"
#include "widgets.h"

static volatile enum { PW_NONE, PW_RESTART, PW_OFF } pending;   // volatile: console task publishes, frame loop consumes
static double at;
static bool open_;                 // the three-button menu is up
static bool ask_;                  // its confirmation (Restart / Turn off) is up instead (open_ is false meanwhile)
static bool ask_off;               // which one the confirmation asks about
static bool going;                 // the ✓ was taken: the confirmation is being put away for the transition

// the three buttons: 340 × 76 stadiums, centred, from y 64 to 308 (their round ends inside the glass), above the EdgeButton
#define NB 3
#define BX 63
#define BW 340
#define BH 76
static float btn_y(int i, float top) { return top + i * (BH + 8); }

static int btn_at(float x, float y, float top)
{
    for (int i = 0; i < NB; i++)
        if (x >= BX && x < BX + BW && y >= btn_y(i, top) && y < btn_y(i, top) + BH) return i;
    return -1;
}

static float content_top(void) { return 64; }

static void draw_content(const fig_xf_t *f, float a, float top, float scroll, void *ctx)
{
    float px, py;
    int down = fig_alert_pressed(&px, &py) ? btn_at(px, py, top) : -1;
    static const char *labels[NB] = { "锁定", "重启", "关机" };
    static const char *safeLabels[NB] = { "退出安全模式", "重启", "关机" };
    extern bool fig_safe_mode(void);
    const char *const *L = fig_safe_mode() ? safeLabels : labels;
    static const int icons[NB] = { FIG_ICON_LOCK, FIG_ICON_RESTART, FIG_ICON_POWER };
    (void)top;                                   // (laid out from content_top: three don't fit the centred block)
    top = content_top();
    bool noOff = !fig_has(FIG_HW_POWER_OFF);     // (the CrowPanel runs while it has 5 V: Lock instead of Turn off)
    for (int i = 0; i < NB; i++) {
        fig_button_t b = { .icon = i == 0 && fig_safe_mode() ? FIG_ICON_RESTART : i == 2 && noOff ? FIG_ICON_LOCK : icons[i],
                           .label = i == 2 && noOff ? "锁定" : L[i], .kind = i == 2 ? FIG_BTN_FILLED : FIG_BTN_TONAL,
                           .label_style = &FIG_TYPE_CN_LABEL_MEDIUM };
        fig_button_draw(f, a, &b, BX, btn_y(i, top), BW, BH, BH / 2, 1, down == i);
    }
}

static void close_menu(void *ctx) { open_ = false; }
static void content_tap(float x, float y, void *ctx);

// ---- the confirmation in front of Restart / Turn off: ✕ (or swipe / back) returns to the menu, ✓ starts the transition ----

static void menu_show(void)
{
    ask_ = false;
    open_ = true;
    fig_alert_t A = { .app = NULL, .icon = -1, .content_h = NB * BH + (NB - 1) * 8, .draw_content = draw_content, .dismiss_only = true,
                      .on_content_tap = content_tap, .on_dismiss = close_menu, .on_swiped = close_menu };
    fig_alert_open(&A);
}

static void confirm_yes(void *ctx)
{
    (void)ctx;
    fig_sfx(FIG_SFX_CLICK);
    bool off = ask_off;
    going = true;
    ask_ = false;
    fig_dialogs_close_now();                     // the confirmation leaves at once so the black veil fades in cleanly
    fig_power_begin(off);                        // the frame loop plays the transition and then powers off / restarts
}

static void confirm_cancel(void *ctx)
{
    (void)ctx;
    if (going) return;                           // the ✓ already took it away for the transition
    menu_show();                                 // cancel / swipe away / back: the three choices again, nothing done
}

static void ask_show(bool off)
{
    ask_off = off;
    going = false;
    ask_ = true;
    fig_alert_open(&(fig_alert_t){
        .app = NULL, .icon = off ? FIG_ICON_POWER : FIG_ICON_RESTART,
        .title = off ? "确认关机？" : "确认重启？",
        .text = off ? "设备将完全断电，按顶部按键重新开机。" : "设备将重新启动，导航与连接会短暂中断。",
        .title_style = &FIG_TYPE_CN_TITLE_MEDIUM, .text_style = &FIG_TYPE_CN_BODY_MEDIUM,
        .on_confirm = confirm_yes, .on_dismiss = confirm_cancel, .on_swiped = confirm_cancel,
    });
}

// ---- PLAN-035: the shutdown / restart transition (1.8 s, no cancellation once chosen) ----
#define PW_ANIM_S    1.8f        // total transition (menu selection -> power-off / restart)
#define PW_VEIL_S    0.35f       // black veil fade-in
#define PW_IN_DELAY  0.12f       // icon, ring and label start fading in
#define PW_IN_S      0.32f       // fade-in duration
#define PW_OUT_S     0.42f       // final fade-out of icon/ring/label
#define PW_DIM_S     0.80f       // final brightness easing
#define PW_RING_R    68.0f
#define PW_RING_W    FIG_STROKE_MARK
#define PW_ICON_Y    206.0f
#define PW_LABEL_Y   318.0f

static float pw_smooth(float x)
{
    if (x < 0) return 0;
    if (x > 1) return 1;
    return x * x * (3 - 2 * x);
}

/// Start the transition. Callable from the loop task (power menu) or the console task (`reboot`): publish `pending`
/// last, after `at`, so the frame loop only sees a complete snapshot.
void fig_power_begin(bool off)
{
    at = fig_now();
    pending = off ? PW_OFF : PW_RESTART;
}

bool fig_power_anim_up(void) { return pending != PW_NONE; }

/// Drawn last in draw_all(): a black veil over every layer, then the centre icon inside a clockwise progress ring
/// and a cn24 label. The hash of every frame differs while the ring grows, so unchanged-frame probing never skips it.
void fig_power_draw(void)
{
    int p = pending;
    if (p == PW_NONE) return;
    float t = (float)(fig_now() - at);
    float veil = pw_smooth(t / PW_VEIL_S);
    float inA = pw_smooth((t - PW_IN_DELAY) / PW_IN_S);
    float outA = 1.0f - pw_smooth((t - (PW_ANIM_S - PW_OUT_S)) / PW_OUT_S);
    float uiA = inA * outA;
    fig_xf_t f = { .k = 1 };
    fig_gfx_fill_circle(FIG_X(&f, 233), FIG_Y(&f, 233), 233.0f, fig_rgb(0, 0, 0), veil);   // figos-lint: allow
    if (uiA <= 0.002f) return;
    const fig_theme_t *th = fig_theme();
    float cx = FIG_X(&f, 233), cy = FIG_Y(&f, PW_ICON_Y);
    fig_gfx_arc(cx, cy, PW_RING_R, PW_RING_W, 0, 2 * FIG_PI, th->surfaceContainerHigh, uiA);   // figos-lint: allow
    float prog = t / PW_ANIM_S;
    if (prog > 0) {
        if (prog > 1) prog = 1;
        fig_gfx_arc(cx, cy, PW_RING_R, PW_RING_W, -FIG_PI / 2, -FIG_PI / 2 + prog * 2 * FIG_PI,
                    th->primary, uiA);   // figos-lint: allow
    }
    fig_icon(&f, p == PW_OFF ? FIG_ICON_POWER : FIG_ICON_RESTART, 233, PW_ICON_Y, FIG_ICON_SIZE_L, th->onSurface, uiA);
    fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, p == PW_OFF ? "正在关机" : "正在重启",
                 &f, 233, PW_LABEL_Y, th->onSurfaceVariant, uiA);
}

static void content_tap(float x, float y, void *ctx)
{
    int i = btn_at(x, y, content_top());
    if (i < 0) return;
    fig_sfx(FIG_SFX_CLICK);
    extern bool fig_safe_mode(void);
    extern void fig_restart_safe(bool on);
    if (i == 0 && fig_safe_mode()) { open_ = false; fig_alert_close(); fig_restart_safe(false); return; }   // safe mode: out of it, the streak cleared
    if (i == 0) { open_ = false; fig_alert_close(); extern void fig__screen_lock(bool); fig__screen_lock(true); return; }   // 童锁: freeze the lit screen; a BOOT hold clears it
    if (i == 2 && !fig_has(FIG_HW_POWER_OFF)) { extern void fig__lock_now(void); open_ = false; fig_alert_close(); fig__lock_now(); return; }
    open_ = false;
    ask_show(i == 2);                            // 重启 / 关机 ask first; ✓ starts the transition, ✕ goes back to the menu
}

void fig_power_menu(void)
{
    if ((open_ || ask_) && fig_alert_up()) return;   // the menu or its confirmation is already up
    // an app's alert (an approval) is put away unanswered, as a swipe would: it stays pending in the app
    if (!open_) fig_alert_put_away();
    fig_dialogs_close_now();
    menu_show();
}

bool fig_power_menu_up(void) { return open_ && fig_alert_up(); }
void fig_power_menu_close(void) { if (fig_power_menu_up()) fig_alert_close(); open_ = false; }

/// The frame loop, every frame: eases the brightness down during the transition, then runs the chosen restart or
/// power-off when its 1.8 s are up. The board's boot restores brightness to 100 % after a restart.
void fig_power_step(void)
{
    int p = pending;
    if (p == PW_NONE) return;
    float t = (float)(fig_now() - at);
    if (t < PW_ANIM_S) {
        float dim = pw_smooth((t - (PW_ANIM_S - PW_DIM_S)) / PW_DIM_S);
        int pct = (int)(100.0f * (1.0f - dim));
        board_brightness(pct < 1 ? 1 : pct);
        return;
    }
    pending = PW_NONE;
    if (p == PW_OFF) board_power_off();
    else esp_restart();
}
