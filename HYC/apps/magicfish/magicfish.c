// 小鱼: the MagicFish (Qt/QML) toy ported to figOS's round glass (PLAN-039).
//
// The original ran in a 640x480 rectangle where the fish could swim into the corners. On the round glass the visible
// area is the inscribed circle of the FIG_W x FIG_H panel: radius 233 in the 466 reference space (shape_round_inset).
// Every point the fish can reach — its swim path, Bezier handles, head, body, fins and tail — is clamped inside
// MF_SWIM_R = glass radius - margin - the fish's maximum reach from its centre, so nothing is ever cut off by the
// round bezel. Ripples are allowed near the rim: the OS only sends the chord inside the glass, so they fade out at the
// edge naturally.
//
// Motion: a 180 s looping phase clock drives the tail/body/fin wave. Most of the time the fish cruises continuously
// around the glass like a fish in a bowl — constant slow speed, smooth bounded turn rate, no stopping at waypoints.
// Every 7-13 s it suddenly dashes to a random distant point along a cubic Bezier (wave=2.5, fins fluttering), then
// eases back into the calm cruise without pausing. Tapping sends a cyan ripple and triggers the same quick dash.
// All drawing uses fig_gfx_* in the 466 reference space, through the screen transform f at alpha a.
//
// Angle convention: figOS screen coordinates have y down and +angle clockwise. MagicFish's Qt calcPoint() used
// delta_y = -sin(angle)*length, i.e. +angle is VISUALLY COUNTER-CLOCKWISE. mf_rot(v, deg) converts each original
// relative angle (angle + alpha) into our clockwise frame as -alpha, so the silhouette, fins and tail match Qt exactly.
#include "magicfish.h"

#include <math.h>

// ---- palette (figos-lint: allow — ported from MagicFish's own colours, see allow.txt) ----
#define MF_FISH      fig_hex(0xf45c47)   // figos-lint: allow (鱼身橙红 #F45C47)
#define MF_FIN       fig_hex(0xf45c47)   // figos-lint: allow (鱼鳍半透明橙红)
#define MF_RIPPLE    fig_hex(0x14cbe8)   // figos-lint: allow (水波纹青色 #14CBE8)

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
#define MF_RIPPLE_N  3
#define MF_RIPPLE_LIFE 1.0f

// Calm, continuous bowl-like cruise vs. an occasional sudden dash.
#define MF_CRUISE_SPEED 26.0f          // ref px/s, ~0.36 fish lengths/s: slow and graceful
#define MF_CRUISE_TURN  22.0f          // deg/s, turn radius ~68 px (~1 fish length)
#define MF_RIM_TURN     55.0f          // deg/s when heading outward near the glass, to curve back gently
#define MF_CRUISE_REACH 24.0f          // swap to the next waypoint without stopping within this radius
#define MF_DASH_DIST    130.0f         // a dash always aims at a point at least this far away
#define MF_MODE_CRUISE  0
#define MF_MODE_DASH    1

typedef struct { float x, y; } mf_pt_t;

typedef struct {
    mf_pt_t pos;                          // fish centre, always within MF_SWIM_R of (MF_C, MF_C)
    float heading;                        // radians, 0 at 3 o'clock, clockwise (heading of the fish's nose)
    float t;                              // animation clock, seconds (the Qt 180 s variant animation)
    float u, dur;                         // dash progress 0..1 and duration; dur <= 0: cruising
    mf_pt_t p0, p1, p2, p3;               // cubic Bezier control points for a dash
    mf_pt_t goal;                         // current cruise waypoint (continuous, never paused at)
    float dash_due;                       // next spontaneous dash, on t
    int mode;                             // MF_MODE_CRUISE / MF_MODE_DASH
    int turn;                             // +1 / -1, alternating curve direction
    float rip[MF_RIPPLE_N][3];            // x, y, age (age < 0: unused)
    uint32_t rng;
} mf_st_t;

static mf_st_t st;

static float mf_rand(void)
{
    st.rng = st.rng * 1664525u + 1013904223u;
    return (float)(st.rng >> 8) / 16777216.0f;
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
        if (st.rip[i][2] < 0) { slot = i; break; }
        if (st.rip[i][2] > st.rip[oldest][2]) oldest = i;
        slot = oldest;
    }
    mf_pt_t c = mf_clamp(mf_pt(x, y), MF_GLASS_R - 4.0f);
    st.rip[slot][0] = c.x;
    st.rip[slot][1] = c.y;
    st.rip[slot][2] = 0;
}

static float mf_wrap(float a)
{
    float pi = MF_TAU * 0.5f;
    while (a > pi) a -= MF_TAU;
    while (a < -pi) a += MF_TAU;
    return a;
}

/// Pick the next cruise waypoint gently ahead of the current heading: broad arcs, no abrupt U-turns.
static void mf_pick_goal(void)
{
    for (int i = 0; i < 8; i++) {
        float ang = st.heading + (mf_rand() * 2.0f - 1.0f) * 45.0f * MF_DEG;
        float len = 90.0f + mf_rand() * 80.0f;
        mf_pt_t g = mf_clamp(mf_add(st.pos, mf_pt(cosf(ang) * len, sinf(ang) * len)), MF_SWIM_R * 0.88f);
        mf_pt_t d = mf_sub(g, st.pos);
        if (d.x * d.x + d.y * d.y > 30.0f * 30.0f) { st.goal = g; return; }
    }
    // Cornered near the rim: aim back towards the middle of the bowl.
    st.goal = mf_clamp(mf_pt(MF_C + (mf_rand() - 0.5f) * 60.0f,
                             MF_C + (mf_rand() - 0.5f) * 60.0f), MF_SWIM_R * 0.88f);
}

/// Send the fish along a cubic Bezier to a point inside the round glass; tapped adds a ripple.
static void mf_swim_to(float tx, float ty, bool tapped)
{
    mf_pt_t goal = mf_clamp(mf_pt(tx, ty), MF_SWIM_R);
    mf_pt_t d = mf_pt(cosf(st.heading), sinf(st.heading));
    mf_pt_t n = mf_pt(-d.y * (float)st.turn, d.x * (float)st.turn);
    mf_pt_t delta = mf_sub(goal, st.pos);
    float dist = sqrtf(delta.x * delta.x + delta.y * delta.y);

    st.p0 = st.pos;
    st.p3 = goal;
    st.p1 = mf_clamp(mf_add(st.pos, mf_mul(d, dist * 0.45f + 22.0f)), MF_SWIM_R);
    st.p2 = mf_clamp(mf_add(mf_sub(goal, mf_mul(delta, 0.3f)), mf_mul(n, dist * 0.22f + 8.0f)), MF_SWIM_R);
    st.u = 0;
    st.dur = 0.60f + dist / 300.0f;
    st.mode = MF_MODE_DASH;
    st.turn = -st.turn;
    if (tapped) mf_ripple(tx, ty);
}

/// Sudden burst to a distant point; afterwards the fish resumes the calm cruise with no pause.
static void mf_dash(void)
{
    mf_pt_t goal = st.pos;
    for (int i = 0; i < 12; i++) {
        float ang = mf_rand() * MF_TAU;
        float rad = MF_SWIM_R * (0.45f + 0.50f * mf_rand());
        mf_pt_t g = mf_pt(MF_C + cosf(ang) * rad, MF_C + sinf(ang) * rad);
        mf_pt_t d = mf_sub(g, st.pos);
        if (d.x * d.x + d.y * d.y >= MF_DASH_DIST * MF_DASH_DIST) { goal = g; break; }
    }
    if (goal.x == st.pos.x && goal.y == st.pos.y)
        goal = mf_clamp(mf_pt(2.0f * MF_C - st.pos.x, 2.0f * MF_C - st.pos.y), MF_SWIM_R);
    mf_swim_to(goal.x, goal.y, false);
    st.dash_due = st.t + 7.0f + mf_rand() * 6.0f;
}

/// Continuous, slow bowl-like cruise: bounded turn rate, constant speed, smooth waypoint handover.
static void mf_cruise(float dt)
{
    mf_pt_t d = mf_sub(st.goal, st.pos);
    if (d.x * d.x + d.y * d.y < MF_CRUISE_REACH * MF_CRUISE_REACH) mf_pick_goal();

    float rate = MF_CRUISE_TURN * MF_DEG;
    float rx = st.pos.x - MF_C, ry = st.pos.y - MF_C;
    float rr = sqrtf(rx * rx + ry * ry);
    if (rr > MF_SWIM_R * 0.80f) {
        float outward = (rx * cosf(st.heading) + ry * sinf(st.heading)) / (rr + 0.001f);
        if (outward > 0.2f) rate = MF_RIM_TURN * MF_DEG;
    }
    float want = atan2f(st.goal.y - st.pos.y, st.goal.x - st.pos.x);
    float diff = mf_wrap(want - st.heading);
    float max_d = rate * dt;
    if (diff > max_d) diff = max_d;
    if (diff < -max_d) diff = -max_d;
    st.heading += diff;

    mf_pt_t dir = mf_pt(cosf(st.heading), sinf(st.heading));
    st.pos = mf_clamp(mf_add(st.pos, mf_mul(dir, MF_CRUISE_SPEED * dt)), MF_SWIM_R);
}

static void mf_enter(void)
{
    st.rng = 0x1a2b3c4du;
    st.turn = 1;
    st.t = 0;
    st.u = 0;
    st.dur = 0;
    st.mode = MF_MODE_CRUISE;
    st.heading = -0.6f;
    st.pos = mf_clamp(mf_pt(MF_C + 24.0f, MF_C - 18.0f), MF_SWIM_R);
    for (int i = 0; i < MF_RIPPLE_N; i++) st.rip[i][2] = -1;
    st.dash_due = 4.5f + mf_rand() * 2.5f;
    mf_pick_goal();
}

static void mf_step(float dt)
{
    if (dt > 0.05f) dt = 0.05f;
    st.t += dt;
    for (int i = 0; i < MF_RIPPLE_N; i++)
        if (st.rip[i][2] >= 0) { st.rip[i][2] += dt; if (st.rip[i][2] > MF_RIPPLE_LIFE) st.rip[i][2] = -1; }

    if (st.dur > 0) {
        float u = st.u + dt / st.dur;
        st.u = u > 1.0f ? 1.0f : u;
        // Fast at the start, easing into the target (the Qt updateMove() profile).
        float e = 1.0f - (1.0f - st.u) * (1.0f - st.u);
        mf_pt_t p = mf_clamp(mf_bezier(st.p0, st.p1, st.p2, st.p3, e), MF_SWIM_R);
        float e2 = e + 0.01f > 1.0f ? 1.0f : e + 0.01f;
        mf_pt_t q = mf_clamp(mf_bezier(st.p0, st.p1, st.p2, st.p3, e2), MF_SWIM_R);
        mf_pt_t v = mf_sub(q, p);
        if (v.x * v.x + v.y * v.y > 0.0001f) st.heading = atan2f(v.y, v.x);
        st.pos = p;
        if (st.u >= 1.0f) {
            st.dur = 0;
            st.mode = MF_MODE_CRUISE;
            mf_pick_goal();
        }
    } else {
        if (st.t >= st.dash_due) mf_dash();
        else mf_cruise(dt);
    }
}

static void mf_tap(float x, float y)
{
    mf_swim_to(x, y, true);
    st.dash_due = st.t + 7.0f + mf_rand() * 6.0f;
}

// ---- drawing helpers: reference coordinates -> screen through f, sizes scaled by f->k ----
#define MF_X(x) FIG_X(f, (x))
#define MF_Y(y) FIG_Y(f, (y))
#define MF_K   (f->k)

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
                    float wave, fig_color_t c, float alpha)
{
    mf_pt_t d = mf_pt(cosf(ang), sinf(ang)), n = mf_pt(-d.y, d.x);
    float cur = st.t * MF_CUR_RATE;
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
static void mf_body(const fig_xf_t *f, float a, mf_pt_t p, float seg_r, float mp, float father_ang, float wave)
{
    float cur = st.t * MF_CUR_RATE;
    float ang = father_ang + cosf(cur * 1.5f * wave * MF_DEG) * 15.0f * MF_DEG;
    mf_pt_t d = mf_pt(cosf(ang), sinf(ang)), n = mf_pt(-d.y, d.x);
    mf_pt_t end = mf_add(p, mf_mul(d, -seg_r * (mp + 1.0f)));
    mf_pt_t v[4] = { mf_add(p, mf_mul(n, seg_r)), mf_add(end, mf_mul(n, seg_r * mp)),
                     mf_add(end, mf_mul(n, -seg_r * mp)), mf_add(p, mf_mul(n, -seg_r)) };

    fig_gfx_fill_circle(MF_X(p.x), MF_Y(p.y), seg_r * MF_K, MF_FISH, 0.784f * a);          // figos-lint: allow
    fig_gfx_fill_circle(MF_X(end.x), MF_Y(end.y), seg_r * mp * MF_K, MF_FISH, 0.784f * a); // figos-lint: allow
    mf_poly(f, a, v, 4, MF_FISH, 0.784f);                                                    // figos-lint: allow

    float ang2 = ang + sinf(cur * 1.5f * wave * MF_DEG) * 35.0f * MF_DEG;
    mf_pt_t d2 = mf_pt(cosf(ang2), sinf(ang2)), n2 = mf_pt(-d2.y, d2.x);
    float r2 = seg_r * 0.6f, mp2 = MF_SEG2_MP;
    float len2 = r2 * (mp2 + 2.7f);
    mf_pt_t end2 = mf_add(end, mf_mul(d2, -len2));
    mf_pt_t v2[4] = { mf_add(end, mf_mul(n2, r2)), mf_add(end2, mf_mul(n2, r2 * mp2)),
                      mf_add(end2, mf_mul(n2, -r2 * mp2)), mf_add(end, mf_mul(n2, -r2)) };
    mf_tail(f, a, end, ang2, len2, r2, wave, MF_FISH, 0.784f);                              // figos-lint: allow
    fig_gfx_fill_circle(MF_X(end2.x), MF_Y(end2.y), r2 * mp2 * MF_K, MF_FISH, 0.784f * a); // figos-lint: allow
    mf_poly(f, a, v2, 4, MF_FISH, 0.784f);                                                   // figos-lint: allow
}

/// One pectoral fin: translucent quadratic curve closed back to its root. Flutter only while swimming.
/// MagicFish::paintMyFishFins(): tip at angle ±(180+fin), control bowed outward at ±(115+fin); both point backward
/// away from the body, so the fins never cross into the silhouette.
static void mf_fin(const fig_xf_t *f, float a, mf_pt_t pos, bool upper, float father_ang, float wave, bool start_fin)
{
    float cur = st.t * MF_CUR_RATE;
    float fin_deg = start_fin ? sinf(cur * 16.1f * wave * MF_DEG) * 12.0f : 2.0f;
    mf_pt_t d = mf_pt(cosf(father_ang), sinf(father_ang));
    float sgn = upper ? -1.0f : 1.0f;
    mf_pt_t end = mf_add(pos, mf_mul(mf_rot(d, sgn * (180.0f + fin_deg)), MF_FR * 1.3f));
    mf_pt_t ctrl = mf_add(pos, mf_mul(mf_rot(d, sgn * (115.0f + fin_deg)), MF_FR * 1.3f * 1.8f));
    mf_pt_t v[10];
    int nv = 0;
    mf_quad_pts(v, &nv, pos, ctrl, end, false);
    mf_poly(f, a, v, nv, MF_FIN, 0.47f);                                                     // figos-lint: allow
}

static void mf_fish(const fig_xf_t *f, float a)
{
    // MagicPool: moveFish sets wave=2.5 & fin animation on; after 85% of the step, wave=1.0 & fins stop.
    bool start_fin = st.dur > 0 && st.u < 0.85f;
    float wave = start_fin ? 2.5f : 1.0f;
    float cur = st.t * MF_CUR_RATE;
    mf_pt_t d = mf_pt(cosf(st.heading), sinf(st.heading));
    mf_pt_t head = mf_add(st.pos, mf_mul(d, MF_HEAD_OFF));
    float ang = st.heading + sinf(cur * 1.2f * wave * MF_DEG) * 2.0f * MF_DEG;
    mf_pt_t d1 = mf_pt(cosf(ang), sinf(ang)), n1 = mf_pt(-d1.y, d1.x);

    // Same paint order as MagicFish::paint(): head ellipse, body path, tail segments, then translucent fins.
    fig_gfx_fill_circle(MF_X(head.x), MF_Y(head.y), MF_FR * MF_K, MF_FISH, 0.784f * a);      // figos-lint: allow
    mf_outline(f, a, head, d1, n1, MF_FISH);
    mf_pt_t tail_base = mf_add(head, mf_mul(d1, -MF_BODY_H));
    mf_body(f, a, tail_base, MF_SEG1_R, MF_SEG1_MP, ang, wave);

    mf_pt_t upper = mf_add(head, mf_mul(mf_rot(d1, -110.0f), MF_FR * 0.9f));
    mf_pt_t lower = mf_add(head, mf_mul(mf_rot(d1,  110.0f), MF_FR * 0.9f));
    mf_fin(f, a, upper, true, ang, wave, start_fin);
    mf_fin(f, a, lower, false, ang, wave, start_fin);
}

static void mf_ripples(const fig_xf_t *f, float a)
{
    for (int i = 0; i < MF_RIPPLE_N; i++) {
        float age = st.rip[i][2];
        if (age < 0) continue;
        float r = (4.0f + age * 70.0f) * MF_K;
        float alpha = 0.588f * (1.0f - age) * a;
        float cx = MF_X(st.rip[i][0]), cy = MF_Y(st.rip[i][1]);
        for (int k = 0; k < 4; k++) {
            float rk = r - 15.0f * k * MF_K;
            if (rk > 2.0f) fig_gfx_arc(cx, cy, rk, 3.0f * MF_K, 0, MF_TAU, MF_RIPPLE, alpha);  // figos-lint: allow
        }
    }
}

static void mf_draw(const fig_xf_t *f, float a)
{
    mf_ripples(f, a);
    mf_fish(f, a);
}

static const fig_screen_t MAIN = {
    .name = "magicfish", .app = &MAGICFISH_APP, .time = false, .field = 0,
    .enter = mf_enter, .step = mf_step, .draw = mf_draw, .tap = mf_tap,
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
