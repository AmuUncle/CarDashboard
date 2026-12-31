// 倒车教练: five self-drawn top-down parking manoeuvres on figOS's round glass (PLAN-041).
// Every frame is fully cleared and redrawn at 60 fps with fig_gfx_*; no images, no PSRAM buffers, no flash writes.
// A tap anywhere on the glass cycles to the next manoeuvre; each plays a 9 s loop.
// Trajectories use the exact rear-axle arc kinematics (A/S segments) from
// docs/mockups/parking_coach_ui.html, so both stay in one-for-one lockstep (466 reference space).
#include "parkingcoach.h"
#include <math.h>
#include <stdbool.h>

#define PC_C           233.0f
#define PC_R           233.0f
#define PC_DUR         9.0f
#define PC_FADE        0.18f
#define PC_CAR_L       76.0f
#define PC_CAR_W       38.0f
#define PC_HALF_WB     23.0f          // car body centre is 23 px ahead of the rear axle
#define PC_MAX_SEGS    4

// figos-lint: allow — approved palette from docs/mockups/parking_coach_ui.html
#define PC_BG          fig_hex(0x0a0e14)   // figos-lint: allow
#define PC_ROAD        fig_hex(0x141b24)   // figos-lint: allow
#define PC_EDGE        fig_hex(0x26313e)   // figos-lint: allow
#define PC_NB          fig_hex(0x283442)   // figos-lint: allow
#define PC_NB_EDGE     fig_hex(0x3a4a5c)   // figos-lint: allow
#define PC_CAR         fig_hex(0x7ec8f2)   // figos-lint: allow
#define PC_CAR_TOP     fig_hex(0x4e9cc9)   // figos-lint: allow
#define PC_GLASS       fig_hex(0x26536b)   // figos-lint: allow
#define PC_WHEEL       fig_hex(0xf2f5f8)   // figos-lint: allow
#define PC_LAMP        fig_hex(0xf3dfae)   // figos-lint: allow
#define PC_GOLD        fig_hex(0xe8b866)   // figos-lint: allow
#define PC_GOLD_DIM    fig_hex(0x6e5738)   // figos-lint: allow
#define PC_TXT         fig_hex(0xf2f5f8)   // figos-lint: allow
#define PC_DIM         fig_hex(0x8492a3)   // figos-lint: allow
#define PC_PILL        fig_hex(0x1b2531)   // figos-lint: allow

// Arc DSL (mirrors the HTML's A(R, side, deg) / S(len)):
//   'A': radius r, side +1 = right lock / -1 = left lock, deg = heading sweep (degrees), all in reverse
//   'S': straight reverse len px
// Pose origin is the REAR AXLE; the car centre is rear + PC_HALF_WB * (cos th, sin th).
typedef struct {
    char type;
    float r, side, deg, len;
    const char *cap;
} pc_seg_t;

typedef struct {
    float st_x, st_y, st_deg;       // compiled rear-axle pose at segment start
    float arc_len, t0, t1;          // compiled path length / cumulative range
} pc_comp_t;

typedef struct {
    float cx, cy, deg, w, h;
    bool target;
} pc_box_t;

typedef struct {
    const char *name;
    float ch0, ch1;                 // channel band y0..y1
    const pc_box_t *boxes;
    int nboxes;
    float start_x, start_y, start_deg;  // rear-axle start pose
    const pc_seg_t *segs;
    int nsegs;
} pc_mode_t;

typedef struct {
    float x, y, deg, steer;
    const char *cap;
} pc_state_t;

// Geometry is copied verbatim from M[] in docs/mockups/parking_coach_ui.html.
#define PC_A(r_, side_, deg_, cap_) { 'A', r_, side_, deg_, 0.0f, cap_ }
#define PC_S(len_, cap_)            { 'S', 0, 0, 0, len_, cap_ }

static const pc_box_t BOX_LEFT[] = {
    { 169, 194, 0, 66, 104, false }, { 241, 194, 0, 66, 104, true }, { 313, 194, 0, 66, 104, false },
};
static const pc_box_t BOX_RIGHT[] = {
    { 169, 272, 0, 66, 104, false }, { 241, 272, 0, 66, 104, true }, { 313, 272, 0, 66, 104, false },
};
static const pc_box_t BOX_PARALLEL_L[] = {
    { 112, 184, 0,  96, 48, false }, { 244, 184, 0, 148, 48, true }, { 388, 184, 0, 100, 48, false },
};
static const pc_box_t BOX_PARALLEL_R[] = {
    { 112, 282, 0,  96, 48, false }, { 244, 282, 0, 148, 48, true }, { 388, 282, 0, 100, 48, false },
};
static const pc_box_t BOX_ANGLED[] = {
    { 91, 180, 45, 104, 66, false }, { 225, 180, 45, 104, 66, true }, { 359, 180, 45, 104, 66, false },
};

static const pc_seg_t SEGS_LEFT[] = {
    PC_A(56, -1, 60, "左打满"), PC_A(85, -1, 30, "回一把"), PC_S(47.50f, "回正直倒"),
};
static const pc_seg_t SEGS_RIGHT[] = {
    PC_A(56,  1, 60, "右打满"), PC_A(85,  1, 30, "回一把"), PC_S(47.50f, "回正直倒"),
};
static const pc_seg_t SEGS_PARALLEL_L[] = {
    PC_A(64, -1, 30, "左打满"), PC_A(85, -1, 14, "回一把"),
    PC_S(79.07f, "回正直倒"), PC_A(50, 1, 44, "右打满摆正"),
};
static const pc_seg_t SEGS_PARALLEL_R[] = {
    PC_A(64,  1, 30, "右打满"), PC_A(85,  1, 14, "回一把"),
    PC_S(79.07f, "回正直倒"), PC_A(50, -1, 44, "左打满摆正"),
};
static const pc_seg_t SEGS_ANGLED[] = {
    PC_A(56, -1, 38, "左打满"), PC_A(140, -1, 7, "回一点对线"), PC_S(144.34f, "回正直倒"),
};

#define PC_ARR(a) a, (int)(sizeof(a) / sizeof((a)[0]))
static const pc_mode_t MODES[] = {
    { "左倒车入库", 250, 328, PC_ARR(BOX_LEFT),       300.89f, 289.0f, 0.0f, PC_ARR(SEGS_LEFT) },
    { "右倒车入库", 138, 216, PC_ARR(BOX_RIGHT),      300.89f, 177.0f, 0.0f, PC_ARR(SEGS_RIGHT) },
    { "左侧方位",   214, 326, PC_ARR(BOX_PARALLEL_L), 361.15f, 274.0f, 0.0f, PC_ARR(SEGS_PARALLEL_L) },
    { "右侧方位",   140, 252, PC_ARR(BOX_PARALLEL_R), 361.15f, 192.0f, 0.0f, PC_ARR(SEGS_PARALLEL_R) },
    { "斜角倒车入库", 252, 326, PC_ARR(BOX_ANGLED),    358.08f, 289.0f, 0.0f, PC_ARR(SEGS_ANGLED) },
};
#define PC_NMODES ((int)(sizeof(MODES) / sizeof(MODES[0])))

static const fig_screen_t MAIN;
static int s_mode;
static float s_t;                 // 0..1 cycle phase
static float s_fade = 1.0f;       // fade-in after a tap
static bool s_compiled;
static pc_comp_t s_comp[PC_NMODES][PC_MAX_SEGS];
static float s_total[PC_NMODES];

static float pc_seg_len(const pc_seg_t *s)
{
    return s->type == 'A' ? s->r * fabsf(s->deg) * FIG_PI / 180.0f : s->len;
}

// Exact rear-axle kinematics: reverse left lock increases heading, reverse right lock decreases it.
static void pc_apply_pose(float px, float py, float pdeg, const pc_seg_t *s, float frac,
                          float *ox, float *oy, float *odeg)
{
    float th0 = pdeg * FIG_PI / 180.0f;
    if (s->type == 'S') {
        float d = s->len * frac;
        *ox = px - d * cosf(th0);
        *oy = py - d * sinf(th0);
        *odeg = pdeg;
        return;
    }
    float sd = s->side;
    float len = s->r * fabsf(s->deg) * FIG_PI / 180.0f * frac;
    float th = th0 - sd * len / s->r;
    float cx = px + s->r * cosf(th0 + sd * FIG_PI / 2.0f);
    float cy = py + s->r * sinf(th0 + sd * FIG_PI / 2.0f);
    *ox = cx + s->r * cosf(th - sd * FIG_PI / 2.0f);
    *oy = cy + s->r * sinf(th - sd * FIG_PI / 2.0f);
    *odeg = th * 180.0f / FIG_PI;
}

static void pc_compile(void)
{
    if (s_compiled) return;
    s_compiled = true;
    for (int i = 0; i < PC_NMODES; i++) {
        const pc_mode_t *m = &MODES[i];
        float x = m->start_x, y = m->start_y, deg = m->start_deg, d = 0.0f;
        for (int j = 0; j < m->nsegs; j++) {
            const pc_seg_t *s = &m->segs[j];
            pc_comp_t *c = &s_comp[i][j];
            c->st_x = x; c->st_y = y; c->st_deg = deg;
            c->arc_len = pc_seg_len(s);
            c->t0 = d; d += c->arc_len; c->t1 = d;
            pc_apply_pose(x, y, deg, s, 1.0f, &x, &y, &deg);
        }
        s_total[i] = d;
    }
}

static void pc_pose_at(int mode, float dist, pc_state_t *out)
{
    const pc_mode_t *m = &MODES[mode];
    const float total = s_total[mode];
    float d = dist < 0.0f ? 0.0f : (dist > total ? total : dist);
    int i = m->nsegs - 1;
    for (int j = 0; j < m->nsegs; j++) {
        if (d <= s_comp[mode][j].t1 + 1e-6f) { i = j; break; }
    }
    const pc_seg_t *s = &m->segs[i];
    const pc_comp_t *c = &s_comp[mode][i];
    float u = c->arc_len > 0.0f ? (d - c->t0) / c->arc_len : 0.0f;
    float rx, ry, rdeg;
    pc_apply_pose(c->st_x, c->st_y, c->st_deg, s, u, &rx, &ry, &rdeg);
    float r = rdeg * FIG_PI / 180.0f;
    out->x = rx + PC_HALF_WB * cosf(r);
    out->y = ry + PC_HALF_WB * sinf(r);
    out->deg = rdeg;
    float raw = s->type == 'A' ? s->side * fminf(1.0f, 56.0f / s->r) : 0.0f;
    float ramp = fminf(1.0f, (d - c->t0) / fmaxf(1e-3f, fminf(10.0f, c->arc_len * 0.14f)));
    out->steer = raw * ramp;
    out->cap = (d >= total - 0.6f) ? "入位完成" : s->cap;
}

static void pc_rot(float cx, float cy, float deg, float u, float v, float *x, float *y)
{
    float r = deg * FIG_PI / 180.0f, c = cosf(r), s = sinf(r);
    *x = cx + u * c - v * s;
    *y = cy + u * s + v * c;
}

static void pc_map(const fig_xf_t *f, float x, float y, float *mx, float *my)
{
    *mx = FIG_X(f, x);
    *my = FIG_Y(f, y);
}

static void pc_line(const fig_xf_t *f, float x0, float y0, float x1, float y1, float w, fig_color_t c, float a)
{
    float ax, ay, bx, by;
    pc_map(f, x0, y0, &ax, &ay);
    pc_map(f, x1, y1, &bx, &by);
    fig_gfx_line(ax, ay, bx, by, w * f->k, c, a);   // figos-lint: allow (endpoints mapped through f)
}

static void pc_circle(const fig_xf_t *f, float x, float y, float r, fig_color_t c, float a)
{
    fig_circle(f, x, y, r, c, a);
}

// Rounded rectangle as 16 rotated vertices (works at any heading, unlike fill_rrect).
static void pc_rrect_poly(const fig_xf_t *f, float cx, float cy, float deg, float w, float h, float rad,
                          fig_color_t fill, float a)
{
    float ah = w / 2.0f, bh = h / 2.0f, r = fminf(rad, fminf(ah, bh));
    float ox[4] = { ah - r, -ah + r, -ah + r, ah - r };
    float oy[4] = { bh - r, bh - r, -bh + r, -bh + r };
    float st[4] = { 0.0f, 90.0f, 180.0f, 270.0f };
    float xy[2 * 16];                               // 16 vertices, each (x, y)
    for (int k = 0; k < 4; k++) {
        for (int j = 0; j <= 3; j++) {
            float an = (st[k] + j * 30.0f) * FIG_PI / 180.0f;
            float x, y, u = ox[k] + r * cosf(an), v = oy[k] + r * sinf(an);
            pc_rot(cx, cy, deg, u, v, &x, &y);
            pc_map(f, x, y, &xy[(k * 4 + j) * 2], &xy[(k * 4 + j) * 2 + 1]);
        }
    }
    fig_gfx_fill_poly(xy, 16, fill, a);             // figos-lint: allow (vertices mapped through f)
}

static void pc_dashed_rrect(const fig_xf_t *f, float cx, float cy, float deg, float w, float h, float rad,
                            fig_color_t c, float a)
{
    float ah = w / 2.0f, bh = h / 2.0f, r = fminf(rad, fminf(ah, bh));
    float ox[4] = { ah - r, -ah + r, -ah + r, ah - r };
    float oy[4] = { bh - r, bh - r, -bh + r, -bh + r };
    float st[4] = { 0.0f, 90.0f, 180.0f, 270.0f };
    for (int k = 0; k < 4; k++) {
        for (int j = 0; j < 3; j++) {
            if (j == 1) continue;                       // 2 dashes + 1 gap per corner
            float a0 = (st[k] + j * 30.0f) * FIG_PI / 180.0f;
            float a1 = (st[k] + (j + 1) * 30.0f) * FIG_PI / 180.0f;
            float x0, y0, x1, y1;
            pc_rot(cx, cy, deg, ox[k] + r * cosf(a0), oy[k] + r * sinf(a0), &x0, &y0);
            pc_rot(cx, cy, deg, ox[k] + r * cosf(a1), oy[k] + r * sinf(a1), &x1, &y1);
            pc_line(f, x0, y0, x1, y1, 1.3f, c, a);
        }
    }
    // Straight edges between corner arcs: bottom, left, top, right.
    float sx[4] = { ah - r, -ah, -ah + r, ah }, sy[4] = { bh, bh - r, -bh, -bh + r };
    float ex[4] = { -ah + r, -ah, ah - r, ah }, ey[4] = { bh, -bh + r, -bh, bh - r };
    for (int k = 0; k < 4; k++) {
        for (int j = 0; j < 4; j++) {
            float u0 = sx[k] + (ex[k] - sx[k]) * (j / 4.0f);
            float v0 = sy[k] + (ey[k] - sy[k]) * (j / 4.0f);
            float u1 = sx[k] + (ex[k] - sx[k]) * ((j + 0.62f) / 4.0f);
            float v1 = sy[k] + (ey[k] - sy[k]) * ((j + 0.62f) / 4.0f);
            float x0, y0, x1, y1;
            pc_rot(cx, cy, deg, u0, v0, &x0, &y0);
            pc_rot(cx, cy, deg, u1, v1, &x1, &y1);
            pc_line(f, x0, y0, x1, y1, 1.3f, c, a);
        }
    }
}

// Flat-ended rotated rectangle (4 vertices). Unlike fig_gfx_line (round caps), this matches
// the HTML's stroke-linecap="butt" wheel exactly: 42 px long, 9 px wide, square ends.
static void pc_rect_poly(const fig_xf_t *f, float cx, float cy, float deg, float w, float h,
                         fig_color_t fill, float a)
{
    float ah = w / 2.0f, bh = h / 2.0f, xy[8];
    for (int i = 0; i < 4; i++) {
        float u = (i == 0 || i == 3) ? ah : -ah;
        float v = (i == 0 || i == 1) ? bh : -bh;
        float x, y;
        pc_rot(cx, cy, deg, u, v, &x, &y);
        pc_map(f, x, y, &xy[2 * i], &xy[2 * i + 1]);
    }
    fig_gfx_fill_poly(xy, 4, fill, a);             // figos-lint: allow (vertices mapped through f)
}

static void pc_draw_car(const fig_xf_t *f, float x, float y, float deg, float a)
{
    // Wheels first (under the body): all four stay square to the body (no steering animation),
    // the body masks the middle, leaving 2 px square tyre stubs at the sides.
    for (int i = 0; i < 2; i++) {
        float u = i == 0 ? 23.0f : -23.0f, cx, cy;
        pc_rot(x, y, deg, u, 0.0f, &cx, &cy);
        pc_rect_poly(f, cx, cy, deg, 9.0f, 42.0f, PC_WHEEL, a);
    }
    pc_rrect_poly(f, x, y, deg, PC_CAR_L, PC_CAR_W, 10.0f, PC_CAR, a);
    pc_rrect_poly(f, x, y, deg, 44.0f, 26.0f, 6.0f, PC_CAR_TOP, a);
    for (int i = 0; i < 2; i++) {
        float u = i == 0 ? 20.0f : -18.0f, x0, y0, x1, y1;
        pc_rot(x, y, deg, u, -9.0f, &x0, &y0);
        pc_rot(x, y, deg, u, 9.0f, &x1, &y1);
        pc_line(f, x0, y0, x1, y1, 1.2f, PC_GLASS, a);
    }
    for (int i = 0; i < 2; i++) {
        float v = i == 0 ? -12.0f : 12.0f, px, py;
        pc_rot(x, y, deg, 36.0f, v, &px, &py);
        pc_circle(f, px, py, 2.2f, PC_LAMP, a);
    }
}

static void pc_scene(const fig_xf_t *f, float a, int mode)
{
    const pc_mode_t *m = &MODES[mode];
    // Full clear of the round glass each frame.
    fig_circle(f, PC_C, PC_C, PC_R, PC_BG, 1.0f);
    float mx, my;
    pc_map(f, PC_C, PC_C, &mx, &my);
    fig_gfx_arc(mx, my, 224.0f * f->k, FIG_STROKE_HAIRLINE * f->k, 0.0f, FIG_PI * 2.0f, PC_EDGE, a); // figos-lint: allow

    // Channel band + dashed centre line.
    fig_rrect(f, 42.0f, m->ch0, 382.0f, m->ch1 - m->ch0, 14.0f, PC_ROAD, a);   // figos-lint: allow
    pc_line(f, 58.0f, m->ch0, 408.0f, m->ch0, 0.8f, PC_EDGE, a);
    pc_line(f, 58.0f, m->ch1, 408.0f, m->ch1, 0.8f, PC_EDGE, a);
    float mid = (m->ch0 + m->ch1) / 2.0f;
    for (float x = 76.0f; x <= 392.0f; x += 44.0f) pc_line(f, x, mid - 5.0f, x + 18.0f, mid - 5.0f, 1.1f, PC_EDGE, a);

    for (int i = 0; i < m->nboxes; i++) {
        const pc_box_t *b = &m->boxes[i];
        if (b->target) pc_dashed_rrect(f, b->cx, b->cy, b->deg, b->w, b->h, 9.0f, PC_GOLD, a);
        else {
            pc_rrect_poly(f, b->cx, b->cy, b->deg, b->w, b->h, 9.0f, PC_NB, a);
            float lx1, ly1, lx2, ly2;
            pc_rot(b->cx, b->cy, b->deg, -b->w / 2.0f + 14.0f, -b->h / 2.0f + 7.0f, &lx1, &ly1);
            pc_rot(b->cx, b->cy, b->deg, -b->w / 2.0f + 14.0f,  b->h / 2.0f - 7.0f, &lx2, &ly2);
            pc_line(f, lx1, ly1, lx2, ly2, 1.4f, PC_NB_EDGE, a);
        }
    }
    // Full planned path of the car centre (dim dashed, fixed 5-on / 6-off arc-length dashes).
    for (float d0 = 0.0f; d0 < s_total[mode]; d0 += 11.0f) {
        pc_state_t p0, p1;
        pc_pose_at(mode, d0, &p0);
        pc_pose_at(mode, fminf(d0 + 5.0f, s_total[mode]), &p1);
        pc_line(f, p0.x, p0.y, p1.x, p1.y, 1.6f, PC_GOLD_DIM, a);
    }
}

static void draw(const fig_xf_t *f, float a)
{
    pc_compile();
    const pc_mode_t *m = &MODES[s_mode];
    float dist = s_total[s_mode] * s_t;
    pc_state_t s;
    pc_pose_at(s_mode, dist, &s);
    pc_scene(f, a, s_mode);

    // Walked path (solid amber), sampled along the exact kinematics.
    float d = 0.0f;
    pc_state_t prev;
    pc_pose_at(s_mode, 0.0f, &prev);
    while (d < dist) {
        float dn = fminf(d + 8.0f, dist);
        pc_state_t cur;
        pc_pose_at(s_mode, dn, &cur);
        pc_line(f, prev.x, prev.y, cur.x, cur.y, 2.0f, PC_GOLD, a * 0.9f);
        prev = cur;
        d = dn;
    }
    pc_draw_car(f, s.x, s.y, s.deg, a * s_fade);

    // Outer cycle arc: 12 o'clock clockwise, exactly one full turn per 9 s loop (0..100 %).
    float a0 = -FIG_PI * 0.5f, sweep = FIG_PI * 2.0f * s_t;
    float cx, cy;
    pc_map(f, PC_C, PC_C, &cx, &cy);
    if (sweep > 0.0005f) {
        int parts = (int)ceilf(sweep / FIG_PI);
        if (parts < 1) parts = 1;
        for (int k = 0; k < parts; k++) {
            float s0 = a0 + sweep * (float)k / (float)parts;
            float s1 = a0 + sweep * (float)(k + 1) / (float)parts;
            fig_gfx_arc(cx, cy, 224.0f * f->k, 3.0f * f->k, s0, s1, PC_GOLD, a * 0.9f); // figos-lint: allow
        }
    }

    fig_text_mid(&FIG_TYPE_CN_TITLE_MEDIUM, "倒车教练", f, PC_C, 74.0f, PC_TXT, a);
    static const float dots[PC_NMODES] = { 201.0f, 217.0f, 233.0f, 249.0f, 265.0f };
    for (int k = 0; k < PC_NMODES; k++) {
        if (k == s_mode) pc_circle(f, dots[k], 120.0f, 3.6f, PC_GOLD, a);
        else {
            float dx, dy;
            pc_map(f, dots[k], 120.0f, &dx, &dy);
            fig_gfx_arc(dx, dy, 2.6f * f->k, 0.9f * f->k, 0.0f, FIG_PI * 2.0f, PC_DIM, a);  // figos-lint: allow
        }
    }
    fig_rrect(f, 133.0f, 362.0f, 200.0f, 38.0f, 19.0f, PC_EDGE, a);          // figos-lint: allow
    fig_rrect(f, 133.8f, 362.8f, 198.4f, 36.4f, 18.2f, PC_PILL, a);          // figos-lint: allow
    fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, m->name, f, PC_C, 381.0f, PC_TXT, a);
    fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, s.cap, f, PC_C, 418.0f, PC_GOLD, a);
}

static void step(float dt)
{
    s_t += dt / PC_DUR;
    while (s_t >= 1.0f) s_t -= 1.0f;
    if (s_fade < 1.0f) { s_fade += dt / PC_FADE; if (s_fade > 1.0f) s_fade = 1.0f; }
}

static void tap(float x, float y)
{
    float dx = x - PC_C, dy = y - PC_C;
    if (dx * dx + dy * dy > PC_R * PC_R) return;
    s_mode = (s_mode + 1) % PC_NMODES;
    s_t = 0.0f;
    s_fade = 0.25f;
    fig_sfx(FIG_SFX_CLICK);
}

static void on_open(void)
{
    pc_compile();
    s_t = 0.0f;
    s_fade = 1.0f;
    if (fig_nav_has(&MAIN)) fig_nav_jump(NULL);
    fig_nav_push(&MAIN, FIG_ENTER_PUSH);
}

static void draw_icon(const fig_xf_t *f, float a, float cx, float cy, float size)
{
    float k = size / 128.0f, px = FIG_X(f, cx), py = FIG_Y(f, cy), fk = f->k;
    fig_circle(f, cx, cy, size / 2.0f, PC_PILL, a);
    fig_gfx_arc(px, py, size * 0.43f * fk, FIG_STROKE_HAIRLINE * k * fk,
                -FIG_PI * 0.72f, FIG_PI * 0.72f, PC_GOLD, a);  // figos-lint: allow
    fig_rrect(f, cx - 24.0f * k, cy - 26.0f * k, 48.0f * k, 52.0f * k, 7.0f * k, PC_NB, a); // figos-lint: allow
    fig_gfx_arc(px, py, size * 0.17f * fk, FIG_STROKE_HAIRLINE * k * fk, 0.0f, FIG_PI * 2.0f, PC_GOLD, a); // figos-lint: allow
    fig_rrect(f, cx - 9.0f * k, cy + 8.0f * k, 18.0f * k, 34.0f * k, 5.0f * k, PC_CAR, a);   // figos-lint: allow
    fig_gfx_line(FIG_X(f, cx - 6.0f * k), FIG_Y(f, cy + 14.0f * k), // figos-lint: allow
                 FIG_X(f, cx + 6.0f * k), FIG_Y(f, cy + 14.0f * k),
                 2.0f * k * fk, PC_GLASS, a);
}

static const fig_screen_t MAIN = {
    .name = "parkingcoach", .app = &PARKINGCOACH_APP,
    .step = step, .draw = draw, .tap = tap,
};

const fig_app_t PARKINGCOACH_APP = {
    .icon = -1, .draw_icon = draw_icon,
    .id = "parkingcoach", .name = "倒车教练", .seed = 0xE8B866,
    .on_open = on_open,
};
