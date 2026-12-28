// Quick settings (the prototype's SCREENS.qs, sheet 24): a sheet pulled down from the face (or from the top edge of any
// screen), its own TimeText, the battery, tiles (toggles fill in primary and round to CornerMedium; pressed, CornerSmall).
// Pull it up (or the bottom button) to put it away. The Wi-Fi tile was removed in PLAN-012 (fully offline).
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "fig_os.h"
#include "fig_hw.h"
#include "curved_text.h"
#include "figos.h"
#include "fig_device.h"
#include "widgets.h"
#ifndef HOST
#include "fig_bt.h"                                  // BLE link state for the QS status pill
#endif

#define C 233.0f

typedef struct { int icon, iconOff; const char *name; } tile_t;
static const tile_t TILES[] = {
    { FIG_ICON_VOLUME, FIG_ICON_VOLUME, "Volume" },
    { FIG_ICON_LIGHT_MODE, FIG_ICON_LIGHT_MODE, "Brightness" },
    { FIG_ICON_VOLUME_OFF, FIG_ICON_VOLUME_OFF, "Mute" },
    { FIG_ICON_SETTINGS, FIG_ICON_SETTINGS, "Settings" },
    { FIG_ICON_BOLT, FIG_ICON_BOLT, "Keep on" },   // 一键常亮:RAM 状态,开机默认关闭
    { FIG_ICON_CLEAR_NIGHT, FIG_ICON_CLEAR_NIGHT, "Screen off" },
};
#define NTILES (int)(sizeof TILES / sizeof TILES[0])
static fig_spring_t tileR[NTILES];
static int tilePressed = -1;
static bool batPressed;

static void tile_box(int i, float *x, float *y) { *x = 47 + (i % 3) * 128; *y = 128 + (i / 3) * 100; }

// A board with no speaker (the CrowPanel): the Volume tile is Lights (its LEDs' strength, a tap steps it round) and
// Mute is Lock (the screen off now: it has no bottom button's double press); no battery pill.
static bool quiet(void) { return !fig_has(FIG_HW_SPEAKER); }
extern int fig__leds_strength(void);
extern void fig__leds_strength_set(int s);
extern void fig__screen_off_now(void);

static bool tile_on(int i)
{
    switch (i) {
    case 0: return false;                               // (Lights, as Volume: its level behind the icon)
    case 2: return !quiet() && fig_volume() == 0;
    case 4: return fig__always_awake();
    default: return false;
    }
}

static void qs_enter(void)
{
    for (int i = 0; i < NTILES; i++) fig_spring_init(&tileR[i], tile_on(i) ? 36 : 44, FIG_SPRING_WEAR_EXPRESSIVE_FAST_SPATIAL, 0.05f);
    tilePressed = -1; batPressed = false;
}

static void qs_step(float dt)
{
    for (int i = 0; i < NTILES; i++) {
        fig_spring_to(&tileR[i], tilePressed == i ? FIG_RADIUS_S : tile_on(i) ? 36 : 44);
        fig_spring_step(&tileR[i], dt);
    }
}

// Centred Bluetooth / App link pill at the bottom of QS: 204x44, x=131..335 (centre C=233), y=362..406.
// Its bottom (406) stays clear of the bottom-band check threshold (416) and the grabber (438) on the round glass.
// States: 0 BLE unconnected, 1 pairing, 2 BLE connected but the App is not live, 3 App connected.
// "App connected" needs an authenticated link, TX subscribed and a phone write within 40 s (the iOS App sends P
// every 2 s in foreground / 25 s in background). Display-only: no tap action, no device name, no BLE protocol change.
static void qs_bt_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    int st = 0;
#ifndef HOST
    if (fig_bt_is_connected()) st = !fig_bt_is_authenticated() ? 1 : fig_bt_app_online() ? 3 : 2;
#endif
    const char *label = st == 3 ? "App 已连接" : st == 2 ? "等待 App 连接" : st == 1 ? "配对中…" : "蓝牙未连接";
    fig_color_t bg = st == 3 ? th->successContainer : th->surfaceContainerLow;
    fig_color_t badge = st == 3 ? th->success : st == 2 ? th->primary : st == 1 ? th->warningContainer : th->surfaceContainerHigh;
    fig_color_t glyph = st == 3 ? th->onSuccess : st == 2 ? th->onPrimary : st == 1 ? th->onWarningContainer : th->onSurfaceVariant;
    fig_color_t ink = st == 3 ? th->onSuccessContainer : (st == 1 || st == 2) ? th->onSurface : th->onSurfaceVariant;

    fig_text_style_t ts = fig_text_scaled(&FIG_TYPE_CN_LABEL_SMALL, 18.0f / FIG_TYPE_CN_LABEL_SMALL.size);
    const fig_text_layer_t *l = fig_text_layer(&ts, label, 0, 1, FIG_TEXT_LEFT);
    float tw = l ? l->box_w : 0;
    const float cy = 384, r = 14;
    float x0 = C - (r * 2 + 6 + tw) / 2;              // centre the icon badge + label as one group
    fig_rrect(f, 131, 362, 204, 44, 22, bg, a);
    fig_circle(f, x0 + r, cy, r, badge, a);
    fig_icon(f, FIG_ICON_BLUETOOTH, x0 + r, cy, 18, glyph, a);
    if (l) fig_layer(l, f, x0 + r * 2 + 6, cy - l->box_h / 2, ink, a);
}

static void qs_draw(const fig_xf_t *f, float a)
{
    const fig_theme_t *th = fig_theme();
    fig_time_text(f, a, NULL);                               // its own, moving with the sheet
    bool usb = false, charging = false;
    int bat = board_battery(&usb, &charging);
    char b[16];
    if (fig_has(FIG_HW_BATTERY)) {
    snprintf(b, sizeof b, "%d%%", bat < 0 ? 0 : bat);
    fig_rrect(f, 163, 58, 140, 48, 24, th->surfaceContainerLow, a);
    if (batPressed) fig_rrect(f, 163, 58, 140, 48, 24, th->onSurface, a * FIG_STATE_PRESSED);
    const fig_text_layer_t *bl = fig_text_layer(&FIG_TYPE_TITLE_SMALL, b, 0, 1, FIG_TEXT_LEFT);
    float bw = 36 + 8 + (bl ? bl->box_w : 60), bx = C - bw / 2;
    fig_icon(f, FIG_ICON_BATTERY, bx + 18, 82, 36, th->onSurface, a);
    bl = fig_text_layer(&FIG_TYPE_TITLE_SMALL, b, 0, 1, FIG_TEXT_LEFT);
    if (bl) fig_layer(bl, f, bx + 44, 82 - bl->box_h / 2, th->onSurface, a);
    }
    for (int i = 0; i < NTILES; i++) {
        float x, y;
        tile_box(i, &x, &y);
        bool on = tile_on(i);
        fig_rrect(f, x, y, 116, 88, tileR[i].value, on ? th->primary : th->surfaceContainer, a);
        if (i == 0 && quiet()) fig_pill_level(f, a, x, y, 116, 88, tileR[i].value, fig__leds_strength() / 3.0f, th->surfaceContainerHigh);
        else if (i == 0) fig_pill_level(f, a, x, y, 116, 88, tileR[i].value, fig_volume() / 10.0f, th->surfaceContainerHigh);       // the level behind its icon
        if (i == 1) fig_pill_level(f, a, x, y, 116, 88, tileR[i].value, fig_brightness() / 8.0f, th->surfaceContainerHigh);
        if (tilePressed == i) fig_rrect(f, x, y, 116, 88, tileR[i].value, on ? th->onPrimary : th->onSurface, a * FIG_STATE_PRESSED);
        int ic = TILES[i].icon;
        if (quiet() && i == 0) ic = FIG_ICON_LIGHTBULB;
        if (quiet() && i == 2) ic = FIG_ICON_LOCK;
        fig_icon(f, ic, x + 58, y + 44, 44, on ? th->onPrimary : th->onSurface, a);
    }
    qs_bt_draw(f, a);
    // the grabber
    fig_rrect(f, 213, 438, 40, 6, 3, th->outlineVariant, a);
}

static int tile_at(float x, float y)
{
    for (int i = 0; i < NTILES; i++) {
        float tx, ty;
        tile_box(i, &tx, &ty);
        if (x >= tx && x < tx + 116 && y >= ty && y < ty + 88) return i;
    }
    return -1;
}

static void qs_press(float x, float y, bool down)
{
    tilePressed = down ? tile_at(x, y) : -1;
    batPressed = down && fig_has(FIG_HW_BATTERY) && x >= 163 && x < 303 && y >= 58 && y < 106;
}

extern const fig_screen_t FIG_SCREEN_BATTERY, FIG_SCREEN_VOLUME, FIG_SCREEN_BRIGHTNESS;

static void qs_tap(float x, float y)
{
    if (fig_has(FIG_HW_BATTERY) && x >= 163 && x < 303 && y >= 58 && y < 106) { fig_sfx(FIG_SFX_CLICK); fig_nav_push(&FIG_SCREEN_BATTERY, FIG_ENTER_PUSH); return; }
    int i = tile_at(x, y);
    if (i < 0) return;
    if (quiet() && i == 0) { fig__leds_strength_set((fig__leds_strength() + 1) % 4); fig_leds_flash(NULL, 0); return; }
    if (quiet() && i == 2) { fig__screen_off_now(); return; }
    if (i != 2) fig_sfx(FIG_SFX_CLICK);
    switch (i) {
    case 0: case 1: {                                    // the page grows out of its tile and folds back into it
        float tx, ty;
        tile_box(i, &tx, &ty);
        fig_nav_open_from(tx + 58, ty + 44, 44);
        fig_nav_push(i == 0 ? &FIG_SCREEN_VOLUME : &FIG_SCREEN_BRIGHTNESS, FIG_ENTER_PUSH);
        break;
    }
    case 2: fig_mute_toggle(); if (fig_volume()) fig_sfx(FIG_SFX_CLICK); break;
    case 3: fig_nav_push(&FIG_SCREEN_SETTINGS, FIG_ENTER_PUSH); break;
    case 4: fig__always_awake_set(!fig__always_awake()); break;
    case 5: fig__screen_off_now(); break;                           // active screen off: touch off, buttons wake
    }
}

static bool qs_drag(int phase, int axis, float dx, float dy, float v)
{
    if (phase == FIG_DRAG_BEGIN && axis == 1 && dy < 0) fig_nav_grab(FIG_GRAB_SHEET, &FIG_SCREEN_QS, C, 0);
    return false;
}

// the knob over quick settings: the screen's brightness, one step a detent (the gauge on the lights shows it)
static bool qs_rotary(int d)
{
    int b = fig_brightness() + fig_rotary_for(d, 8);
    b = b < 1 ? 1 : b > 8 ? 8 : b;                       // (a fast turn's steps stop at the end)
    if (b == fig_brightness()) return false;
    fig_brightness_set(b);
    fig_rotary_level((b - 1) / 7.0f);
    { extern void fig__leds_tint(uint32_t rgb); fig__leds_tint(0xFFFFFF); }   // brightness: white
    return true;
}
const fig_screen_t FIG_SCREEN_QS = { .name = "quick settings", .time = false, .enter = qs_enter, .step = qs_step, .draw = qs_draw,
                                   .press = qs_press, .tap = qs_tap, .drag = qs_drag,
                                   .swipe = FIG_SWIPE_CONTENT, .rotary = qs_rotary };   // a sideways swipe on it is nothing (back: the left edge)
