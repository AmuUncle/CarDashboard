// PLAN-029: full-screen incoming-call overlay (Apple Watch style), driven by ANCS IncomingCall events.
// Everything here runs on the OS frame loop: no BLE calls, no heap allocations, no blocking.
#include "fig_os.h"
#include "fig_call.h"

#include <math.h>
#include <string.h>

#define CC 233.0f
#define DECLINE_X 136.0f
#define ANSWER_X 330.0f
#define BUTTON_Y 340.0f
#define BUTTON_R 54.0f
#define FEEDBACK_S 1.8f

static inline float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

// Copy at most cap-1 bytes without splitting a UTF-8 sequence.
static void utf8_copy(char *dst, size_t cap, const char *src)
{
    if (cap == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t len = strlen(src), n = 0;
    while (n < len && n < cap - 1) {
        unsigned char c = (unsigned char)src[n];
        size_t seq = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 :
                     (c & 0xF8) == 0xF0 ? 4 : 1;
        if (n + seq > len || n + seq > cap - 1) break;
        memcpy(dst + n, src + n, seq);
        n += seq;
    }
    dst[n] = 0;
}

typedef struct {
    bool up, down, down_on_button;
    uint32_t uid;
    char name[64], subtitle[64];
    bool can_answer, can_decline;
    int phase;                               // 0 ringing, 1 answer feedback, 2 decline feedback
    float phase_t, enter, down_x, down_y;
} call_t;

static call_t C;
static void (*s_action)(uint32_t uid, int action);

void fig_call_set_action_cb(void (*cb)(uint32_t uid, int action)) { s_action = cb; }
bool fig_call_up(void) { return C.up; }

void fig_call_incoming(uint32_t uid, const char *name, const char *subtitle,
                       bool can_answer, bool can_decline)
{
    memset(&C, 0, sizeof C);
    C.up = true;
    C.uid = uid;
    utf8_copy(C.name, sizeof C.name, name && *name ? name : "来电");
    utf8_copy(C.subtitle, sizeof C.subtitle, subtitle);
    C.can_answer = can_answer;
    C.can_decline = can_decline;
    fig_sfx(FIG_SFX_ALARM);
    gfx_invalidate();
}

void fig_call_end(void)
{
    if (!C.up) return;
    memset(&C, 0, sizeof C);
    gfx_invalidate();
}

void fig_call_dismiss(void)
{
    if (!C.up) return;
    fig_call_end();                          // mute: no ANCS action
}

void fig_call_touch_cancel(void)
{
    C.down = false;
    C.down_on_button = false;
}

void fig_call_step(float dt)
{
    if (!C.up) return;
    C.enter += (1.0f - C.enter) * fminf(dt * 14.0f, 1.0f);
    if (C.phase) {
        C.phase_t += dt;
        if (C.phase_t >= FEEDBACK_S) fig_call_end();
    }
}

static void draw_button(const fig_xf_t *f, float a, float cx, int icon, const char *label,
                        fig_color_t fill, fig_color_t ink, bool pressed)
{
    float r = BUTTON_R * (pressed ? 0.90f : 1.0f);
    fig_circle(f, cx, BUTTON_Y, r, fill, a);
    fig_icon(f, icon, cx, BUTTON_Y - 18, 28, ink, a);
    fig_text_mid(&FIG_TYPE_CN_LABEL_MEDIUM, label, f, cx, BUTTON_Y + 26, ink, a);
}

void fig_call_draw(void)
{
    if (!C.up) return;
    const fig_theme_t *th = fig_theme();
    float a = clamp01(C.enter);
    fig_xf_t f = { 0.94f + 0.06f * C.enter, 0, 0 };
    fig_gfx_fill_circle(FIG_REF_C, FIG_REF_C, FIG_REF_C, fig_rgb(0, 0, 0), 1);

    // Top status capsule with a breathing green dot.
    const char *capsule = C.phase == 1 ? "正在接通…" : C.phase == 2 ? "已拒接" : "来电 · iPhone";
    fig_rrect(&f, 146, 62, 174, 34, 17, th->successContainer, a);
    float pulse = 0.65f + 0.35f * sinf((float)fig_now() * 5.0f);
    fig_circle(&f, 166, 79, 5, th->success, a * pulse);
    fig_text_mid(&FIG_TYPE_CN_LABEL_MEDIUM, capsule, &f, 245, 79, th->onSuccessContainer, a);

    // Caller name (up to 2 lines) and its subtitle / source.
    const fig_text_layer_t *tl = fig_text_layer(&FIG_TYPE_CN_TITLE_LARGE, C.name, 340, 2, FIG_TEXT_CENTER);
    if (tl) fig_layer(tl, &f, CC - 170, 140, th->onSurface, a);
    if (C.subtitle[0]) fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, C.subtitle, &f, CC, 236, th->onSurfaceVariant, a);
    fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, "电话 · 正在呼叫", &f, CC, 270, th->onSurfaceVariant, a);

    if (C.phase) {
        bool answered = C.phase == 1;
        fig_color_t fill = answered ? th->successContainer : th->errorContainer;
        fig_color_t ink = answered ? th->onSuccessContainer : th->onErrorContainer;
        fig_circle(&f, CC, BUTTON_Y, 62, fill, a);
        fig_icon(&f, answered ? FIG_ICON_CALL : FIG_ICON_CALL_END, CC, BUTTON_Y - 20, 32, ink, a);
        fig_text_mid(&FIG_TYPE_CN_LABEL_MEDIUM, answered ? "接听中" : "已拒接",
                     &f, CC, BUTTON_Y + 28, ink, a);
    } else {
        if (C.can_decline)
            draw_button(&f, a, DECLINE_X, FIG_ICON_CALL_END, "拒接",
                        th->errorContainer, th->onErrorContainer, C.down && C.down_on_button &&
                        hypotf(C.down_x - DECLINE_X, C.down_y - BUTTON_Y) < BUTTON_R + 8);
        if (C.can_answer)
            draw_button(&f, a, ANSWER_X, FIG_ICON_CALL, "接听",
                        th->successContainer, th->onSuccessContainer, C.down && C.down_on_button &&
                        hypotf(C.down_x - ANSWER_X, C.down_y - BUTTON_Y) < BUTTON_R + 8);
        fig_text_mid(&FIG_TYPE_CN_BODY_EXTRA_SMALL, "右滑静音", &f, CC, 424, th->onSurfaceVariant, a);
    }
}

bool fig_call_touch(bool on, float x, float y)
{
    if (!C.up) return false;
    if (!C.phase) {
        if (on && !C.down) {
            C.down = true;
            C.down_x = x; C.down_y = y;
            C.down_on_button = (C.can_decline && hypotf(x - DECLINE_X, y - BUTTON_Y) < BUTTON_R + 8) ||
                               (C.can_answer  && hypotf(x - ANSWER_X,  y - BUTTON_Y) < BUTTON_R + 8);
        } else if (!on && C.down) {
            C.down = false;
            float dx = x - C.down_x, dy = y - C.down_y;
            if (dx > 55 && fabsf(dy) < 90) { fig_call_dismiss(); return true; }
            if (C.down_on_button) {
                if (C.can_decline && hypotf(x - DECLINE_X, y - BUTTON_Y) < BUTTON_R + 8) {
                    C.phase = 2; C.phase_t = 0;
                    fig_sfx(FIG_SFX_CLICK);
                    if (s_action) s_action(C.uid, 1);
                    return true;
                }
                if (C.can_answer && hypotf(x - ANSWER_X, y - BUTTON_Y) < BUTTON_R + 8) {
                    C.phase = 1; C.phase_t = 0;
                    fig_sfx(FIG_SFX_SUCCESS);
                    if (s_action) s_action(C.uid, 0);
                    return true;
                }
            }
        }
    }
    return true;                             // the incoming call takes every touch while up
}
