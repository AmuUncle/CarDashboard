// 小鱼: the MagicFish (Qt/QML) toy ported to figOS's round glass (PLAN-039).
//
// The original ran in a 640x480 rectangle where the fish could swim into the corners. On the round glass the visible
// area is the inscribed circle of the FIG_W x FIG_H panel: radius 233 in the 466 reference space (shape_round_inset).
// Every point the fish can reach — its swim path, Bezier handles, head, body, fins and tail — is clamped inside
// MF_SWIM_R = glass radius - margin - the fish's maximum reach from its centre, so nothing is ever cut off by the
// round bezel. Ripples are allowed near the rim: the OS only sends the chord inside the glass, so they fade out at the
// edge naturally.
//
// One to three fish share the bowl (default 1 red): a long press opens an AlertDialog with its own buttons
// ("Dialog, own buttons") to pick 1 / 2 / 3 fish — red, green, yellow in that order, all with the same silhouette and
// motion, only the palette differs. Each has its own state machine — a 180 s looping phase clock drives the
// tail/body/fin wave, calm continuous bowl-like cruising most of the time, an occasional sudden dash to a distant
// point, and a cyan ripple + quick dash on tap. A soft separation rule keeps them from overlapping.
// All drawing uses fig_gfx_* in the 466 reference space, through the screen transform f at alpha a.
//
// Angle convention: figOS screen coordinates have y down and +angle clockwise. MagicFish's Qt calcPoint() used
// delta_y = -sin(angle)*length, i.e. +angle is VISUALLY COUNTER-CLOCKWISE. mf_rot(v, deg) converts each original
// relative angle (angle + alpha) into our clockwise frame as -alpha, so the silhouette, fins and tail match Qt exactly.
#include "magicfish.h"

#include <math.h>
#include "fig_widgets.h"

// ---- palette (figos-lint: allow — MagicFish's own colours + green/yellow koi, see allow.txt) ----
#define MF_COL_RED      fig_hex(0xf45c47)   // figos-lint: allow (原版橙红 #F45C47)
#define MF_COL_GREEN    fig_hex(0x3ed47c)   // figos-lint: allow (翠绿 #3ED47C)
#define MF_COL_YELLOW   fig_hex(0xf2c14e)   // figos-lint: allow (锦鲤金/黄 #F2C14E)
#define MF_RIPPLE       fig_hex(0x14cbe8)   // figos-lint: allow (水波纹青色 #14CBE8)

static fig_color_t mf_color(int i)
{
    if (i == 1) return MF_COL_GREEN;
    if (i == 2) return MF_COL_YELLOW;
    return MF_COL_RED;
}

// ---- round glass & fish geometry, in the 466 reference space ----
#define MF_C         233.0f              // glass centre
#define MF_GLASS_R   233.0f              // inscribed circle radius (shape_round_inset)
#define MF_PAD       10.0f               // keep clear of the glass edge and TimeText
#define MF_SCALE     0.5f                // 用户反馈：鱼整体缩小一倍（PLAN-039 §6）
#define MF_FR        (22.0f * MF_SCALE)  // fish head radius (11 px)
#define MF_BODY_H    (MF_FR * 3.2f)      // head centre -> first body joint
#define MF_SEG1_R    (MF_FR * 0.7f)
#define MF_SEG1_MP   0.6f
#define MF_SEG2_R    (MF_SEG1_R * 0.6f)
#define MF_SEG2_MP   0.4f
#define MF_SEG2_L    (MF_SEG2_R * (MF_SEG2_MP + 2.7f))   // second segment / tail length
#define MF_HEAD_OFF  (67.0f * MF_SCALE)  // fish centre -> head centre
#define MF_HALF_SPAN (112.0f * MF_SCALE) // max reach of head, fins and tail from the fish centre
#define MF_SWIM_R    (MF_GLASS_R - MF_PAD - MF_HALF_SPAN)   // 167 px: every path point is inside this circle
#define MF_TAU       6.28318531f
#define MF_DEG       0.0174532925f
#define MF_CUR_RATE  300.0f            // Qt: 180 s animation 0 -> 54000, m_curValue units per second
#define MF_MAX       3                 // up to 3 fish (red, green, yellow)
#define MF_RIPPLE_N  3
#define MF_RIPPLE_LIFE 1.0f

// Calm, continuous bowl-like cruise vs. an occasional sudden dash.
#define MF_CRUISE_SPEED 26.0f          // ref px/s, ~0.36 fish lengths/s: slow and graceful
#define MF_CRUISE_TURN  22.0f          // deg/s, turn radius ~68 px (~1 fish length)
#define MF_RIM_TURN     55.0f          // deg/s when heading outward near the glass, to curve back gently
#define MF_CRUISE_REACH 24.0f          // swap to the next waypoint without stopping within this radius
#define MF_DASH_DIST    130.0f         // a dash always aims at a point at least this far away
#define MF_SEPARATE     68.0f          // soft personal space between fish (~1 fish length)
#define MF_LONG_PRESS   0.55f          // seconds held before the fish-count dialog opens

typedef struct { float x, y; } mf_pt_t;

typedef struct {
    mf_pt_t pos;                          // fish centre, always within MF_SWIM_R of (MF_C, MF_C)
    float heading;                        // radians, 0 at 3 o'clock, clockwise (heading of the fish's nose)
    float t;                              // animation clock, seconds (the Qt 180 s variant animation)
    float u, dur;                         // dash progress 0..1 and duration; dur <= 0: cruising
    mf_pt_t p0, p1, p2, p3;               // cubic Bezier control points for a dash
    mf_pt_t goal;                         // current cruise waypoint (continuous, never paused at)
    float dash_due;                       // next spontaneous dash, on t
    int turn;                             // +1 / -1, alternating curve direction
    uint32_t rng;
} mf_st_t;

static mf_st_t fish[MF_MAX];
static float rip[MF_RIPPLE_N][3];         // x, y, age (age < 0: unused); shared by all fish
static int n_fish = 1;                    // default: one red fish (saved in the app's store)
static bool pressed;                      // a finger is down on the fish screen
static float press_t;                     // how long it has been held
static bool long_fired;                   // the long press already opened the dialog
static double ignore_tap_at;              // swallow the tap that ends a long press
static double menu_opened_at;             // ignore the finger-up that opened the dialog

static void mf_menu_open(void);

// ---- drawing helpers: reference coordinates -> screen through f, sizes scaled by f->k ----
#define MF_X(x) FIG_X(f, (x))
#define MF_Y(y) FIG_Y(f, (y))
#define MF_K   (f->k)

static float mf_rand(mf_st_t *s)
{
    s->rng = s->rng * 1664525u + 1013904223u;
    return (float)(s->rng >> 8) / 16777216.0f;
}

/// Clamp a point to the circle centred on the glass, radius rmax (all in reference space).
static mf_pt_t mf_clamp(mf_pt_t p, float rmax)
{
    float dx = p.x - MF_C, dy = p.y - MF_C, d2 = dx * dx + dy * dy;
    if (d2 > rmax * rmax && d2 > 0.0001f) {
        float k = rmax / sqrtf(d2);
        p.x = MF_C + dx * k;
        p.y = MF_C + dy * k;
    }
    return p;
}

static mf_pt_t mf_pt(float x, float y) { mf_pt_t p = { x, y }; return p; }
static mf_pt_t mf_add(mf_pt_t a, mf_pt_t b) { return mf_pt(a.x + b.x, a.y + b.y); }
static mf_pt_t mf_sub(mf_pt_t a, mf_pt_t b) { return mf_pt(a.x - b.x, a.y - b.y); }
static mf_pt_t mf_mul(mf_pt_t a, float k) { return mf_pt(a.x * k, a.y * k); }

/// Rotate v clockwise by deg in screen coordinates (y down).
static mf_pt_t mf_rot(mf_pt_t v, float deg)
{
    float r = deg * MF_DEG, c = cosf(r), s = sinf(r);
    return mf_pt(v.x * c - v.y * s, v.x * s + v.y * c);
}

static mf_pt_t mf_bezier(mf_pt_t p0, mf_pt_t p1, mf_pt_t p2, mf_pt_t p3, float t)
{
    float s = 1.0f - t;
    return mf_add(mf_add(mf_mul(p0, s * s * s), mf_mul(p1, 3 * s * s * t)),
                  mf_add(mf_mul(p2, 3 * s * t * t), mf_mul(p3, t * t * t)));
}

static void mf_ripple(float x, float y)
{
    int slot = 0, oldest = 0;
    for (int i = 0; i < MF_RIPPLE_N; i++) {
        if (rip[i][2] < 0) { slot = i; break; }
        if (rip[i][2] > rip[oldest][2]) oldest = i;
        slot = oldest;
    }
    mf_pt_t c = mf_clamp(mf_pt(x, y), MF_GLASS_R - 4.0f);
    rip[slot][0] = c.x;
    rip[slot][1] = c.y;
    rip[slot][2] = 0;
}

static float mf_wrap(float a)
{
    float pi = MF_TAU * 0.5f;
    while (a > pi) a -= MF_TAU;
    while (a < -pi) a += MF_TAU;
    return a;
}

/// Pick the next cruise waypoint gently ahead of the current heading: broad arcs, no abrupt U-turns.
static void mf_pick_goal(mf_st_t *s)
{
    for (int i = 0; i < 8; i++) {
        float ang = s->heading + (mf_rand(s) * 2.0f - 1.0f) * 45.0f * MF_DEG;
        float len = 90.0f + mf_rand(s) * 80.0f;
        mf_pt_t g = mf_clamp(mf_add(s->pos, mf_pt(cosf(ang) * len, sinf(ang) * len)), MF_SWIM_R * 0.88f);
        mf_pt_t d = mf_sub(g, s->pos);
        if (d.x * d.x + d.y * d.y > 30.0f * 30.0f) { s->goal = g; return; }
    }
    // Cornered near the rim: aim back towards the middle of the bowl.
    s->goal = mf_clamp(mf_pt(MF_C + (mf_rand(s) - 0.5f) * 60.0f,
                             MF_C + (mf_rand(s) - 0.5f) * 60.0f), MF_SWIM_R * 0.88f);
}

/// Send the fish along a cubic Bezier to a point inside the round glass; tapped adds a ripple.
static void mf_swim_to(mf_st_t *s, float tx, float ty, bool tapped)
{
    mf_pt_t goal = mf_clamp(mf_pt(tx, ty), MF_SWIM_R);
    mf_pt_t d = mf_pt(cosf(s->heading), sinf(s->heading));
    mf_pt_t n = mf_pt(-d.y * (float)s->turn, d.x * (float)s->turn);
    mf_pt_t delta = mf_sub(goal, s->pos);
    float dist = sqrtf(delta.x * delta.x + delta.y * delta.y);

    s->p0 = s->pos;
    s->p3 = goal;
    s->p1 = mf_clamp(mf_add(s->pos, mf_mul(d, dist * 0.45f + 22.0f)), MF_SWIM_R);
    s->p2 = mf_clamp(mf_add(mf_sub(goal, mf_mul(delta, 0.3f)), mf_mul(n, dist * 0.22f + 8.0f)), MF_SWIM_R);
    s->u = 0;
    s->dur = 0.60f + dist / 300.0f;
    s->turn = -s->turn;
    if (tapped) mf_ripple(tx, ty);
}

/// The next fish in the bowl, or NULL when swimming alone.
static mf_st_t *mf_other(int idx)
{
    return n_fish > 1 ? &fish[(idx + 1) % n_fish] : NULL;
}

/// Sudden burst to a distant point; afterwards the fish resumes the calm cruise with no pause.
static void mf_dash(mf_st_t *s, int idx)
{
    mf_st_t *other = mf_other(idx);
    mf_pt_t goal = s->pos;
    for (int i = 0; i < 12; i++) {
        float ang = mf_rand(s) * MF_TAU;
        float rad = MF_SWIM_R * (0.45f + 0.50f * mf_rand(s));
        mf_pt_t g = mf_pt(MF_C + cosf(ang) * rad, MF_C + sinf(ang) * rad);
        mf_pt_t d = mf_sub(g, s->pos);
        bool far = d.x * d.x + d.y * d.y >= MF_DASH_DIST * MF_DASH_DIST;
        bool clear = true;
        if (other) {
            mf_pt_t o = mf_sub(g, other->pos);
            clear = o.x * o.x + o.y * o.y >= MF_SEPARATE * MF_SEPARATE;
        }
        if (far && clear) { goal = g; break; }
    }
    if (goal.x == s->pos.x && goal.y == s->pos.y)
        goal = mf_clamp(mf_pt(2.0f * MF_C - s->pos.x, 2.0f * MF_C - s->pos.y), MF_SWIM_R);
    mf_swim_to(s, goal.x, goal.y, false);
    s->dash_due = s->t + 7.0f + mf_rand(s) * 6.0f;
}

/// Continuous, slow bowl-like cruise: bounded turn rate, constant speed, soft separation, smooth waypoint handover.
static void mf_cruise(mf_st_t *s, int idx, float dt)
{
    mf_pt_t d = mf_sub(s->goal, s->pos);
    if (d.x * d.x + d.y * d.y < MF_CRUISE_REACH * MF_CRUISE_REACH) mf_pick_goal(s);

    float rate = MF_CRUISE_TURN * MF_DEG;
    float rx = s->pos.x - MF_C, ry = s->pos.y - MF_C;
    float rr = sqrtf(rx * rx + ry * ry);
    if (rr > MF_SWIM_R * 0.80f) {
        float outward = (rx * cosf(s->heading) + ry * sinf(s->heading)) / (rr + 0.001f);
        if (outward > 0.2f) rate = MF_RIM_TURN * MF_DEG;
    }
    float want = atan2f(s->goal.y - s->pos.y, s->goal.x - s->pos.x);
    mf_st_t *other = mf_other(idx);
    if (other) {
        float ox = s->pos.x - other->pos.x, oy = s->pos.y - other->pos.y;
        float od = sqrtf(ox * ox + oy * oy);
        if (od < MF_SEPARATE && od > 0.001f) {
            float w = (1.0f - od / MF_SEPARATE) * 0.7f;
            float sx = cosf(want) * (1.0f - w) + (ox / od) * w;
            float sy = sinf(want) * (1.0f - w) + (oy / od) * w;
            want = atan2f(sy, sx);
        }
    }
    float diff = mf_wrap(want - s->heading);
    float max_d = rate * dt;
    if (diff > max_d) diff = max_d;
    if (diff < -max_d) diff = -max_d;
    s->heading += diff;

    mf_pt_t dir = mf_pt(cosf(s->heading), sinf(s->heading));
    s->pos = mf_clamp(mf_add(s->pos, mf_mul(dir, MF_CRUISE_SPEED * dt)), MF_SWIM_R);
}

/// Start each fish at a distinct corner, with its own deterministic LCG and staggered first dash.
static void mf_init_fish(int idx)
{
    static const uint32_t seed[MF_MAX] = { 0x1a2b3c4du, 0x5e7a19c3u, 0x7d3b91a5u };
    static const mf_pt_t home[MF_MAX]  = {
        { MF_C + 24.0f, MF_C - 18.0f }, { MF_C - 36.0f, MF_C + 26.0f }, { MF_C - 22.0f, MF_C - 40.0f }
    };
    static const float head[MF_MAX]    = { -0.6f, 2.4f, 0.7f };
    mf_st_t *s = &fish[idx];
    s->rng = seed[idx];
    s->turn = 1;
    s->t = 0;
    s->u = 0;
    s->dur = 0;
    s->heading = head[idx];
    s->pos = mf_clamp(home[idx], MF_SWIM_R);
    s->dash_due = (4.5f + idx * 1.5f) + mf_rand(s) * (2.5f + idx * 0.5f);
    mf_pick_goal(s);
}

static void mf_enter(void)
{
    int saved = 1;
    int len = 0;
    if (fig_store_get(&MAGICFISH_APP, "count", &saved, sizeof saved, &len) == FIG_OK && len == sizeof saved &&
        saved >= 1 && saved <= MF_MAX) n_fish = saved;
    else n_fish = 1;
    for (int i = 0; i < n_fish; i++) mf_init_fish(i);
    for (int i = 0; i < MF_RIPPLE_N; i++) rip[i][2] = -1;
    pressed = false;
    long_fired = false;
    ignore_tap_at = 0;
    menu_opened_at = 0;
}

static void mf_step(float dt)
{
    if (dt > 0.05f) dt = 0.05f;
    if (pressed && !long_fired) {
        press_t += dt;
        if (press_t >= MF_LONG_PRESS) {
            long_fired = true;
            pressed = false;
            ignore_tap_at = fig_now() + 1.0f;
            mf_menu_open();
        }
    }
    for (int i = 0; i < MF_RIPPLE_N; i++)
        if (rip[i][2] >= 0) { rip[i][2] += dt; if (rip[i][2] > MF_RIPPLE_LIFE) rip[i][2] = -1; }

    for (int i = 0; i < n_fish; i++) {
        mf_st_t *s = &fish[i];
        s->t += dt;
        if (s->dur > 0) {
            float u = s->u + dt / s->dur;
            s->u = u > 1.0f ? 1.0f : u;
            // Fast at the start, easing into the target (the Qt updateMove() profile).
            float e = 1.0f - (1.0f - s->u) * (1.0f - s->u);
            mf_pt_t p = mf_clamp(mf_bezier(s->p0, s->p1, s->p2, s->p3, e), MF_SWIM_R);
            float e2 = e + 0.01f > 1.0f ? 1.0f : e + 0.01f;
            mf_pt_t q = mf_clamp(mf_bezier(s->p0, s->p1, s->p2, s->p3, e2), MF_SWIM_R);
            mf_pt_t v = mf_sub(q, p);
            if (v.x * v.x + v.y * v.y > 0.0001f) s->heading = atan2f(v.y, v.x);
            s->pos = p;
            if (s->u >= 1.0f) {
                s->dur = 0;
                mf_pick_goal(s);
            }
        } else {
            if (s->t >= s->dash_due) mf_dash(s, i);
            else mf_cruise(s, i, dt);
        }
    }
}

static void mf_press(float x, float y, bool down)
{
    (void)x; (void)y;
    if (down) { pressed = true; press_t = 0; long_fired = false; }
    else { pressed = false; long_fired = false; }
}

static void mf_tap(float x, float y)
{
    if (fig_now() < ignore_tap_at) return;
    // The nearer fish answers the tap; the others keep cruising undisturbed.
    int best = 0;
    float bd = (fish[0].pos.x - x) * (fish[0].pos.x - x) + (fish[0].pos.y - y) * (fish[0].pos.y - y);
    for (int i = 1; i < n_fish; i++) {
        float d = (fish[i].pos.x - x) * (fish[i].pos.x - x) + (fish[i].pos.y - y) * (fish[i].pos.y - y);
        if (d < bd) { bd = d; best = i; }
    }
    mf_swim_to(&fish[best], x, y, true);
    fish[best].dash_due = fish[best].t + 7.0f + mf_rand(&fish[best]) * 6.0f;
}

// ---- "Dialog, own buttons": long press picks 1 / 2 / 3 fish (red, green, yellow) ----
#define MF_BX 63
#define MF_BW 340
#define MF_BH 76
#define MF_BGAP 8
static float mf_btn_y(int i) { return 64 + i * (MF_BH + MF_BGAP); }
static int mf_btn_at(float x, float y)
{
    for (int i = 0; i < MF_MAX; i++)
        if (x >= MF_BX && x < MF_BX + MF_BW && y >= mf_btn_y(i) && y < mf_btn_y(i) + MF_BH) return i;
    return -1;
}

static void mf_menu_draw(const fig_xf_t *f, float a, float top, float scroll, void *ctx)
{
    (void)top; (void)scroll; (void)ctx;
    float px, py;
    int down = fig_alert_pressed(&px, &py) ? mf_btn_at(px, py) : -1;
    static const char *const labels[MF_MAX] = { "1 条", "2 条", "3 条" };
    for (int i = 0; i < MF_MAX; i++) {
        fig_button_t b = { .icon = -1, .label = labels[i], .label_style = &FIG_TYPE_CN_LABEL_MEDIUM,
                           .kind = i + 1 == n_fish ? FIG_BTN_FILLED : FIG_BTN_TONAL,
                           .trailing = i + 1 == n_fish ? FIG_TRAIL_CHECK : FIG_TRAIL_NONE };
        fig_button_draw(f, a, &b, MF_BX, mf_btn_y(i), MF_BW, MF_BH, MF_BH / 2, 1, down == i);
        for (int j = 0; j <= i; j++) {
            float cx = MF_X(MF_BX + 223 + j * 20), cy = MF_Y(mf_btn_y(i) + MF_BH / 2);
            fig_gfx_fill_circle(cx, cy, 7.0f * MF_K, mf_color(j), a);                    // figos-lint: allow
        }
    }
}

static void mf_menu_tap(float x, float y, void *ctx)
{
    (void)ctx;
    if (fig_now() < menu_opened_at + 0.55) return;   // the lifting finger of the long press is not a choice
    int i = mf_btn_at(x, y);
    if (i < 0) return;
    fig_sfx(FIG_SFX_CLICK);
    int n = i + 1;
    if (n != n_fish) {
        int old = n_fish;
        n_fish = n;
        for (int j = old; j < n; j++) mf_init_fish(j);
        fig_store_put(&MAGICFISH_APP, "count", &n_fish, sizeof n_fish);
    }
    fig_alert_close();
}

static void mf_menu_open(void)
{
    fig_sfx(FIG_SFX_CLICK);
    menu_opened_at = fig_now();
    fig_alert_open(&(fig_alert_t){ .app = &MAGICFISH_APP, .icon = -1,
                                   .content_h = MF_MAX * MF_BH + (MF_MAX - 1) * MF_BGAP,
                                   .draw_content = mf_menu_draw, .dismiss_only = true,
                                   .on_content_tap = mf_menu_tap });
}

static void mf_poly(const fig_xf_t *f, float a, const mf_pt_t *v, int n, fig_color_t c, float alpha)
{
    float xy[40];
    for (int i = 0; i < n && i < 20; i++) { xy[2 * i] = MF_X(v[i].x); xy[2 * i + 1] = MF_Y(v[i].y); }
    fig_gfx_fill_poly(xy, n < 20 ? n : 20, c, alpha * a);   // figos-lint: allow (顶点已 FIG_X/FIG_Y 变换)
}

/// Sample a Qt-style quadratic curve into out; skip_first avoids duplicating a shared start point.
static void mf_quad_pts(mf_pt_t *out, int *n, mf_pt_t p0, mf_pt_t pc, mf_pt_t p1, bool skip_first)
{
    for (int i = skip_first ? 1 : 0; i <= 8; i++) {
        float t = i / 8.0f, s = 1.0f - t;
        out[(*n)++] = mf_pt(s * s * p0.x + 2 * s * t * pc.x + t * t * p1.x,
                            s * s * p0.y + 2 * s * t * pc.y + t * t * p1.y);
    }
}

/// Body silhouette, mirroring MagicFish::paint()'s closed QPainterPath:
/// pos1 -> quad(central_left, pos2) -> pos3 -> quad(central_right, pos4) -> pos1.
/// Both control points sit ~130° behind the head and outside the body, not perpendicular at the head.
static void mf_outline(const fig_xf_t *f, float a, mf_pt_t head, mf_pt_t d, mf_pt_t n, fig_color_t c)
{
    mf_pt_t tail = mf_add(head, mf_mul(d, -MF_BODY_H));
    mf_pt_t p1 = mf_add(head, mf_mul(mf_rot(d,  80.0f), MF_FR));
    mf_pt_t cl = mf_add(head, mf_mul(mf_rot(d, 130.0f), MF_BODY_H * 0.56f));
    mf_pt_t p2 = mf_add(tail, mf_mul(n,  MF_FR * 0.7f));
    mf_pt_t p3 = mf_add(tail, mf_mul(n, -MF_FR * 0.7f));
    mf_pt_t cr = mf_add(head, mf_mul(mf_rot(d, -130.0f), MF_BODY_H * 0.56f));
    mf_pt_t p4 = mf_add(head, mf_mul(mf_rot(d,  -80.0f), MF_FR));
    mf_pt_t v[20];
    int nv = 0;
    mf_quad_pts(v, &nv, p1, cl, p2, false);
    v[nv++] = p3;
    mf_quad_pts(v, &nv, p3, cr, p4, true);
    mf_poly(f, a, v, nv, c, 0.882f);                                                         // figos-lint: allow
}

/// The tail: MagicFish::paintMyTail()'s two overlapping triangles from the second joint to e1/e2.
static void mf_tail(const fig_xf_t *f, float a, mf_pt_t base, float ang, float len, float max_w,
                    float wave, fig_color_t c, float alpha, mf_st_t *s)
{
    mf_pt_t d = mf_pt(cosf(ang), sinf(ang)), n = mf_pt(-d.y, d.x);
    float cur = s->t * MF_CUR_RATE;
    float w = fabsf(sinf(cur * 1.7f * wave * MF_DEG) * max_w + MF_FR * 0.6f);
    float w2 = w - MF_FR / 1.5f;
    mf_pt_t e1 = mf_add(base, mf_mul(d, -len));
    mf_pt_t e2 = mf_add(base, mf_mul(d, -(len - MF_FR / 3.0f)));
    mf_pt_t q1 = mf_add(e1, mf_mul(n,  w)), q2 = mf_add(e1, mf_mul(n, -w));
    mf_pt_t q3 = mf_add(e2, mf_mul(n, w2)), q4 = mf_add(e2, mf_mul(n, -w2));
    mf_pt_t inner[3] = { base, q3, q4 };
    mf_pt_t outer[3] = { base, q1, q2 };
    mf_poly(f, a, inner, 3, c, alpha);
    mf_poly(f, a, outer, 3, c, alpha);
}

/// Two segmented body joints plus the tail, each swinging with an increasing phase lag (paintMyBody / paintMyBody2).
static void mf_body(const fig_xf_t *f, float a, mf_pt_t p, float seg_r, float mp, float father_ang,
                    float wave, fig_color_t c, mf_st_t *s)
{
    float cur = s->t * MF_CUR_RATE;
    float ang = father_ang + cosf(cur * 1.5f * wave * MF_DEG) * 15.0f * MF_DEG;
    mf_pt_t d = mf_pt(cosf(ang), sinf(ang)), n = mf_pt(-d.y, d.x);
    mf_pt_t end = mf_add(p, mf_mul(d, -seg_r * (mp + 1.0f)));
    mf_pt_t v[4] = { mf_add(p, mf_mul(n, seg_r)), mf_add(end, mf_mul(n, seg_r * mp)),
                     mf_add(end, mf_mul(n, -seg_r * mp)), mf_add(p, mf_mul(n, -seg_r)) };

    fig_gfx_fill_circle(MF_X(p.x), MF_Y(p.y), seg_r * MF_K, c, 0.784f * a);                 // figos-lint: allow
    fig_gfx_fill_circle(MF_X(end.x), MF_Y(end.y), seg_r * mp * MF_K, c, 0.784f * a);        // figos-lint: allow
    mf_poly(f, a, v, 4, c, 0.784f);                                                          // figos-lint: allow

    float ang2 = ang + sinf(cur * 1.5f * wave * MF_DEG) * 35.0f * MF_DEG;
    mf_pt_t d2 = mf_pt(cosf(ang2), sinf(ang2)), n2 = mf_pt(-d2.y, d2.x);
    float r2 = seg_r * 0.6f, mp2 = MF_SEG2_MP;
    float len2 = r2 * (mp2 + 2.7f);
    mf_pt_t end2 = mf_add(end, mf_mul(d2, -len2));
    mf_pt_t v2[4] = { mf_add(end, mf_mul(n2, r2)), mf_add(end2, mf_mul(n2, r2 * mp2)),
                      mf_add(end2, mf_mul(n2, -r2 * mp2)), mf_add(end, mf_mul(n2, -r2)) };
    mf_tail(f, a, end, ang2, len2, r2, wave, c, 0.784f, s);
    fig_gfx_fill_circle(MF_X(end2.x), MF_Y(end2.y), r2 * mp2 * MF_K, c, 0.784f * a);       // figos-lint: allow
    mf_poly(f, a, v2, 4, c, 0.784f);                                                         // figos-lint: allow
}

/// One pectoral fin: translucent quadratic curve closed back to its root. Slow gentle flutter while cruising,
/// larger fast flutter while dashing. MagicFish::paintMyFishFins(): tip at angle ±(180+fin), control bowed
/// outward at ±(115+fin); both point backward away from the body, so the fins never cross into the silhouette.
static void mf_fin(const fig_xf_t *f, float a, mf_pt_t pos, bool upper, float father_ang,
                   bool start_fin, fig_color_t c, mf_st_t *s)
{
    float cur = s->t * MF_CUR_RATE;
    // cur is in degrees: 300 deg/s, so 8.4 -> ~7 Hz (dash), 1.1 -> ~0.9 Hz (cruise). The fins never freeze.
    float fin_deg = start_fin ? 6.0f + 14.0f * sinf(cur * 8.4f * MF_DEG)
                              : 6.0f + 5.0f * sinf(cur * 1.1f * MF_DEG);
    mf_pt_t d = mf_pt(cosf(father_ang), sinf(father_ang));
    float sgn = upper ? -1.0f : 1.0f;
    mf_pt_t end = mf_add(pos, mf_mul(mf_rot(d, sgn * (180.0f + fin_deg)), MF_FR * 1.3f));
    mf_pt_t ctrl = mf_add(pos, mf_mul(mf_rot(d, sgn * (115.0f + fin_deg)), MF_FR * 1.3f * 1.8f));
    mf_pt_t v[10];
    int nv = 0;
    mf_quad_pts(v, &nv, pos, ctrl, end, false);
    mf_poly(f, a, v, nv, c, 0.47f);                                                          // figos-lint: allow
}

static void mf_fish(const fig_xf_t *f, float a, mf_st_t *s, fig_color_t c)
{
    // MagicPool: moveFish sets wave=2.5 & fin animation on; after 85% of the step, wave=1.0 & fins stop.
    bool start_fin = s->dur > 0 && s->u < 0.85f;
    float wave = start_fin ? 2.5f : 1.0f;
    float cur = s->t * MF_CUR_RATE;
    mf_pt_t d = mf_pt(cosf(s->heading), sinf(s->heading));
    mf_pt_t head = mf_add(s->pos, mf_mul(d, MF_HEAD_OFF));
    float ang = s->heading + sinf(cur * 1.2f * wave * MF_DEG) * 2.0f * MF_DEG;
    mf_pt_t d1 = mf_pt(cosf(ang), sinf(ang)), n1 = mf_pt(-d1.y, d1.x);

    // Same paint order as MagicFish::paint(): head ellipse, body path, tail segments, then translucent fins.
    fig_gfx_fill_circle(MF_X(head.x), MF_Y(head.y), MF_FR * MF_K, c, 0.784f * a);           // figos-lint: allow
    mf_outline(f, a, head, d1, n1, c);
    mf_pt_t tail_base = mf_add(head, mf_mul(d1, -MF_BODY_H));
    mf_body(f, a, tail_base, MF_SEG1_R, MF_SEG1_MP, ang, wave, c, s);

    mf_pt_t upper = mf_add(head, mf_mul(mf_rot(d1, -110.0f), MF_FR * 0.9f));
    mf_pt_t lower = mf_add(head, mf_mul(mf_rot(d1,  110.0f), MF_FR * 0.9f));
    mf_fin(f, a, upper, true, ang, start_fin, c, s);
    mf_fin(f, a, lower, false, ang, start_fin, c, s);
}

static void mf_ripples(const fig_xf_t *f, float a)
{
    for (int i = 0; i < MF_RIPPLE_N; i++) {
        float age = rip[i][2];
        if (age < 0) continue;
        float r = (4.0f + age * 70.0f) * MF_K;
        float alpha = 0.588f * (1.0f - age) * a;
        float cx = MF_X(rip[i][0]), cy = MF_Y(rip[i][1]);
        for (int k = 0; k < 4; k++) {
            float rk = r - 15.0f * k * MF_K;
            if (rk > 2.0f) fig_gfx_arc(cx, cy, rk, 3.0f * MF_K, 0, MF_TAU, MF_RIPPLE, alpha);  // figos-lint: allow
        }
    }
}

static void mf_draw(const fig_xf_t *f, float a)
{
    mf_ripples(f, a);
    for (int i = 0; i < n_fish; i++) mf_fish(f, a, &fish[i], mf_color(i));
}

static const fig_screen_t MAIN = {
    .name = "magicfish", .app = &MAGICFISH_APP, .time = false, .field = 0,
    .enter = mf_enter, .step = mf_step, .draw = mf_draw, .press = mf_press, .tap = mf_tap,
};

static void mf_on_open(void)
{
    fig_nav_push(&MAIN, FIG_ENTER_PUSH);
}

extern const fig_app_icon_t MAGICFISH_ICON;   // magicfish_icon.c (res/icons/magicfish.png)

const fig_app_t MAGICFISH_APP = {
    .id = "magicfish", .name = "小鱼", .icon = -1, .icon_image = &MAGICFISH_ICON,
    .seed = 0xF45C47, .on_open = mf_on_open,
};
