// 倒车教练: five self-drawn top-down parking manoeuvres on figOS's round glass (PLAN-041 / PLAN-042).
// PLAN-042 upgrades to real scale (21 px/m) and real-world cue points: F(len) forward setup/centering,
// A(R,side,deg)/S(len) reverse kinematics, and per-segment cue metadata (gear/cap/cue/mark/mirror).
// Every frame is fully cleared and redrawn at 60 fps with fig_gfx_*; no images, no PSRAM buffers, no flash writes.
// A tap anywhere on the glass cycles to the next manoeuvre; each plays a 9 s loop.
// Geometry mirrors docs/mockups/parking_coach_ui.html one-for-one (466 reference space).
#include "parkingcoach.h"
#include <math.h>
#include <stdbool.h>

#define PC_C           233.0f
#define PC_R           233.0f
#define PC_DUR         9.0f
#define PC_FADE        0.18f
#define PC_CAR_L       96.0f          // 4.6 m at 21 px/m
#define PC_CAR_W       38.0f          // 1.8 m
#define PC_HALF_WB     27.0f          // car centre is 27 px ahead of the rear axle (wheelbase 57 px)
#define PC_R_FULL      78.0f          // full-lock rear-axle radius (~36 deg front steer)
#define PC_MAX_SEGS    6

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

// Arc DSL:
//   'F': forward len px (D gear, setup / centring)
//   'S': straight reverse len px
//   'A': reverse arc radius r, side +1 = right lock / -1 = left lock, deg = heading sweep
// Pose origin is the REAR AXLE; the car centre is rear + PC_HALF_WB * (cos th, sin th).
typedef struct {
    char type;
    float r, side, deg, len;
    char gear, mirror;                 // 'D'/'R'; 'L'/'R'/'N' mirror cue
    const char *cap, *cue;             // action / what to look at
    float mark_x, mark_y;              // cue landmark on the scene
} pc_seg_t;

typedef struct {
    float st_x, st_y, st_deg;
    float arc_len, t0, t1;
} pc_comp_t;

typedef struct {
    float cx, cy, deg, w, h;
    int kind;                          // 0=neighbour, 1=target, 2=front car, 3=rear car
} pc_box_t;

typedef struct {
    int type;                          // 0=vertical, 1=parallel, 2=angled
    float a, b, c, mx, my;             // vertical: mouthY/bottomY/cornerX; parallel: ty/bumperX/BpillarX
} pc_refs_t;

typedef struct {
    const char *name;
    float ch0, ch1;
    const pc_box_t *boxes;
    int nboxes;
    pc_refs_t refs;
    float start_x, start_y, start_deg;
    const pc_seg_t *segs;
    int nsegs;
} pc_mode_t;

typedef struct {
    float x, y, deg, steer, mark_x, mark_y;
    char gear, mirror;
    const char *cap, *cue;
} pc_state_t;

#define PC_SEG(t_,r_,side_,deg_,len_,g_,mir_,cap_,cue_,mx_,my_) \
    { t_, r_, side_, deg_, len_, g_, mir_, cap_, cue_, mx_, my_ }
#define PC_F(len_,g_,mir_,cap_,cue_,mx_,my_)    PC_SEG('F',0,0,0,len_,g_,mir_,cap_,cue_,mx_,my_)
#define PC_S(len_,g_,mir_,cap_,cue_,mx_,my_)    PC_SEG('S',0,0,0,len_,g_,mir_,cap_,cue_,mx_,my_)
#define PC_A(r_,side_,deg_,g_,mir_,cap_,cue_,mx_,my_) PC_SEG('A',r_,side_,deg_,0,g_,mir_,cap_,cue_,mx_,my_)

static const pc_box_t BOX_LEFT[] = {
    { 180, 190, 0, 38,  96, 0 }, { 233, 190, 0, 53, 108, 1 }, { 286, 190, 0, 38, 96, 0 },
};
static const pc_box_t BOX_RIGHT[] = {
    { 180, 276, 0, 38,  96, 0 }, { 233, 276, 0, 53, 108, 1 }, { 286, 276, 0, 38, 96, 0 },
};
static const pc_box_t BOX_PARALLEL_L[] = {
    { 105, 178, 0,  96, 38, 3 }, { 229, 178, 0, 148, 53, 1 }, { 351, 178, 0, 96, 38, 2 },
};
static const pc_box_t BOX_PARALLEL_R[] = {
    { 105, 288, 0,  96, 38, 3 }, { 229, 288, 0, 148, 53, 1 }, { 351, 288, 0, 96, 38, 2 },
};
static const pc_box_t BOX_ANGLED[] = {
    { 185, 215, 45, 111, 53, 1 }, { 222.5, 177.5, 45, 96, 38, 0 }, { 260, 140, 45, 96, 38, 0 },
};

static const pc_seg_t SEGS_LEFT[] = {
    PC_F(60.0f, 'D', 'N', "向前开约一车位", "距库边线 1.5 米 · 停稳挂倒挡", 318.6f, 244.0f),
    PC_A(78.0f, -1, 55.0f, 'R', 'L', "左打死 · 低速倒", "左镜下沿盖控制线 → 打死", 318.6f, 244.0f),
    PC_A(120.0f, -1, 35.0f, 'R', 'R', "回半圈 · 看库角", "右后轮距库角约 30 厘米 → 回半圈", 259.5f, 244.0f),
    PC_S(29.41f, 'R', 'R', "回正直倒 · 到位停", "车身与库线平行 → 回正，镜盖库底线停", 233.0f, 136.0f),
};
static const pc_seg_t SEGS_RIGHT[] = {
    PC_F(60.0f, 'D', 'N', "向前开约一车位", "距库边线 1.5 米 · 停稳挂倒挡", 318.6f, 222.0f),
    PC_A(78.0f, 1, 55.0f, 'R', 'L', "右打死 · 低速倒", "左镜下沿盖控制线 → 打死", 318.6f, 222.0f),
    PC_A(120.0f, 1, 35.0f, 'R', 'R', "回半圈 · 看库角", "右后轮距库角约 30 厘米 → 回半圈", 259.5f, 222.0f),
    PC_S(29.41f, 'R', 'R', "回正直倒 · 到位停", "车身与库线平行 → 回正，镜盖库底线停", 233.0f, 330.0f),
};
static const pc_seg_t SEGS_PARALLEL_L[] = {
    PC_F(60.0f, 'D', 'R', "向前开 · 与前车平行", "相距 0.5 米 · 后视镜对齐 B 柱", 351.0f, 178.0f),
    PC_A(70.0f, -1, 45.0f, 'R', 'L', "左打满 · 缓慢倒", "车身与前车成 45° → 回正", 303.0f, 178.0f),
    PC_S(4.0f, 'R', 'R', "回正直倒", "车头越过前车尾保险杠线 → 反打满", 303.0f, 178.0f),
    PC_A(70.0f, 1, 45.0f, 'R', 'R', "右打满 · 车头摆正", "车身与车位平行 → 回正", 229.0f, 178.0f),
    PC_F(12.0f, 'D', 'N', "前拉居中", "前后留余量约 1.3 米", 229.0f, 178.0f),
};
static const pc_seg_t SEGS_PARALLEL_R[] = {
    PC_F(60.0f, 'D', 'R', "向前开 · 与前车平行", "相距 0.5 米 · 后视镜对齐 B 柱", 351.0f, 288.0f),
    PC_A(70.0f, 1, 45.0f, 'R', 'R', "右打满 · 缓慢倒", "车身与前车成 45° → 回正", 303.0f, 288.0f),
    PC_S(4.0f, 'R', 'L', "回正直倒", "车头越过前车尾保险杠线 → 反打满", 303.0f, 288.0f),
    PC_A(70.0f, -1, 45.0f, 'R', 'L', "左打满 · 车头摆正", "车身与车位平行 → 回正", 229.0f, 288.0f),
    PC_F(12.0f, 'D', 'N', "前拉居中", "前后留余量约 1.3 米", 229.0f, 288.0f),
};
static const pc_seg_t SEGS_ANGLED[] = {
    PC_F(60.0f, 'D', 'L', "顺斜线前进摆位", "左镜对准目标位边线", 222.5f, 177.5f),
    PC_A(78.0f, -1, 38.0f, 'R', 'L', "左打满 · 对斜库线", "车身接近 45° → 回一点", 185.0f, 215.0f),
    PC_A(140.0f, -1, 7.0f, 'R', 'L', "回一点对正库线", "车身与库线平行 → 回正", 185.0f, 215.0f),
    PC_S(100.73f, 'R', 'N', "回正沿库线直倒", "车尾距库底约 0.3 米 → 停", 145.8f, 175.8f),
};

#define PC_ARR(a) a, (int)(sizeof(a) / sizeof((a)[0]))
static const pc_mode_t MODES[] = {
    { "左倒车入库", 244, 330, PC_ARR(BOX_LEFT),       { 0, 244, 136, 259.5f, 0, 0 },
      258.60f, 294.50f, 0.0f, PC_ARR(SEGS_LEFT) },
    { "右倒车入库", 136, 222, PC_ARR(BOX_RIGHT),      { 0, 222, 330, 259.5f, 0, 0 },
      258.60f, 171.50f, 0.0f, PC_ARR(SEGS_RIGHT) },
    { "左侧方位",   205, 305, PC_ARR(BOX_PARALLEL_L), { 1, 178, 303, 351, 0, 0 },
      226.00f, 226.50f, 0.0f, PC_ARR(SEGS_PARALLEL_L) },
    { "右侧方位",   161, 261, PC_ARR(BOX_PARALLEL_R), { 1, 288, 303, 351, 0, 0 },
      226.00f, 239.50f, 0.0f, PC_ARR(SEGS_PARALLEL_R) },
    { "斜角倒车入库", 272, 340, PC_ARR(BOX_ANGLED),   { 2, 0, 0, 0, 185, 215 },
      237.96f, 295.00f, 0.0f, PC_ARR(SEGS_ANGLED) },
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
    if (s->type == 'F') {
        float d = s->len * frac;
        *ox = px + d * cosf(th0);
        *oy = py + d * sinf(th0);
        *odeg = pdeg;
        return;
    }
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
    float raw = s->type == 'A' ? s->side * fminf(1.0f, PC_R_FULL / s->r) : 0.0f;
    float ramp = fminf(1.0f, (d - c->t0) / fmaxf(1e-3f, fminf(10.0f, c->arc_len * 0.14f)));
    out->steer = raw * ramp;
    out->gear = s->gear;
    out->mirror = s->mirror;
    out->mark_x = s->mark_x;
    out->mark_y = s->mark_y;
    out->cap = (d >= total - 0.6f) ? "入位完成" : s->cap;
    out->cue = s->cue;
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

static void pc_dashed_line(const fig_xf_t *f, float x0, float y0, float x1, float y1,
                           float w, fig_color_t c, float a, float on, float gap)
{
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    if (len < 0.01f) return;
    float ux = dx / len, uy = dy / len;
    for (float d = 0.0f; d < len; d += on + gap) {
        float e = fminf(d + on, len);
        pc_line(f, x0 + ux * d, y0 + uy * d, x0 + ux * e, y0 + uy * e, w, c, a);
    }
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
    float xy[2 * 16];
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
            if (j == 1) continue;
            float a0 = (st[k] + j * 30.0f) * FIG_PI / 180.0f;
            float a1 = (st[k] + (j + 1) * 30.0f) * FIG_PI / 180.0f;
            float x0, y0, x1, y1;
            pc_rot(cx, cy, deg, ox[k] + r * cosf(a0), oy[k] + r * sinf(a0), &x0, &y0);
            pc_rot(cx, cy, deg, ox[k] + r * cosf(a1), oy[k] + r * sinf(a1), &x1, &y1);
            pc_line(f, x0, y0, x1, y1, 1.3f, c, a);
        }
    }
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

// Flat-ended rotated rectangle (4 vertices). Matches the HTML's stroke-linecap="butt" exactly.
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
    // Wheels first (under the body): four flat white stubs, 2 px outside each side, always square to the body.
    for (int i = 0; i < 2; i++) {
        float u = i == 0 ? 28.5f : -28.5f, cx, cy;
        pc_rot(x, y, deg, u, 0.0f, &cx, &cy);
        pc_rect_poly(f, cx, cy, deg, 9.0f, 42.0f, PC_WHEEL, a);
    }
    pc_rrect_poly(f, x, y, deg, PC_CAR_L, PC_CAR_W, 10.0f, PC_CAR, a);
    pc_rrect_poly(f, x, y, deg, 54.0f, 26.0f, 6.0f, PC_CAR_TOP, a);
    for (int i = 0; i < 2; i++) {
        float u = i == 0 ? 25.0f : -22.0f, x0, y0, x1, y1;
        pc_rot(x, y, deg, u, -9.0f, &x0, &y0);
        pc_rot(x, y, deg, u,  9.0f, &x1, &y1);
        pc_line(f, x0, y0, x1, y1, 1.2f, PC_GLASS, a);
    }
    for (int i = 0; i < 2; i++) {
        float v = i == 0 ? -13.0f : 13.0f, px, py;
        pc_rot(x, y, deg, 45.0f, v, &px, &py);
        pc_circle(f, px, py, 2.2f, PC_LAMP, a);
    }
}

static void pc_neighbour_detail(const fig_xf_t *f, const pc_box_t *b, float a)
{
    float x0, y0, x1, y1, h2 = b->h / 2.0f;
    // B-pillar at car centre.
    pc_rot(b->cx, b->cy, b->deg, 0.0f, -h2, &x0, &y0);
    pc_rot(b->cx, b->cy, b->deg, 0.0f,  h2, &x1, &y1);
    pc_line(f, x0, y0, x1, y1, 1.4f, PC_NB_EDGE, a);
    for (int i = 0; i < 2; i++) {
        float u = i == 0 ? 20.0f : -20.0f;
        pc_rot(b->cx, b->cy, b->deg, u, -h2 + 6.0f, &x0, &y0);
        pc_rot(b->cx, b->cy, b->deg, u,  h2 - 6.0f, &x1, &y1);
        pc_line(f, x0, y0, x1, y1, 1.0f, PC_NB_EDGE, a);
    }
    // Wing mirrors and tail lamps.
    for (int i = 0; i < 2; i++) {
        float v = i == 0 ? -h2 - 3.0f : h2 + 3.0f, px, py;
        pc_rot(b->cx, b->cy, b->deg, 30.0f, v, &px, &py);
        pc_rect_poly(f, px, py, b->deg, 5.0f, 4.0f, PC_NB_EDGE, a);
        pc_rot(b->cx, b->cy, b->deg, -45.0f, i == 0 ? -h2 + 7.0f : h2 - 7.0f, &px, &py);
        pc_rect_poly(f, px, py, b->deg, 4.0f, 4.0f, PC_LAMP, a * 0.45f);
    }
}

static void pc_refs(const fig_xf_t *f, float a, const pc_mode_t *m)
{
    const pc_refs_t *r = &m->refs;
    if (r->type == 0) {                 // vertical bay: control line, corners, bay bottom
        pc_dashed_line(f, 170.0f, r->a, 300.0f, r->a, 1.1f, PC_GOLD_DIM, a, 5.0f, 4.0f);
        pc_line(f, 206.5f, r->b, 259.5f, r->b, 1.2f, PC_GOLD_DIM, a);
        pc_circle(f, 206.5f, r->a, 2.6f, PC_GOLD, a * 0.85f);
        pc_circle(f, r->c, r->a, 2.6f, PC_GOLD, a * 0.85f);
    } else if (r->type == 1) {          // parallel bay: bumper line, kerbs, B-pillar
        pc_dashed_line(f, r->b, r->a - 48.0f, r->b, r->a + 86.0f, 1.1f, PC_GOLD_DIM, a, 5.0f, 4.0f);
        pc_line(f, 155.0f, r->a - 26.5f, 303.0f, r->a - 26.5f, 1.2f, PC_EDGE, a);
        pc_line(f, 155.0f, r->a + 26.5f, 303.0f, r->a + 26.5f, 1.2f, PC_EDGE, a);
        pc_line(f, r->c, r->a - 19.0f, r->c, r->a + 19.0f, 2.0f, PC_GOLD_DIM, a);
    } else {                            // angled bay: centre guide line
        float x0, y0, x1, y1;
        pc_rot(r->mx, r->my, 45.0f, -55.5f, 0.0f, &x0, &y0);
        pc_rot(r->mx, r->my, 45.0f,  55.5f, 0.0f, &x1, &y1);
        pc_dashed_line(f, x0, y0, x1, y1, 1.0f, PC_GOLD_DIM, a, 5.0f, 4.0f);
    }
}

static void pc_scene(const fig_xf_t *f, float a, int mode)
{
    const pc_mode_t *m = &MODES[mode];
    fig_circle(f, PC_C, PC_C, PC_R, PC_BG, 1.0f);   // full clear each frame
    float mx, my;
    pc_map(f, PC_C, PC_C, &mx, &my);
    fig_gfx_arc(mx, my, 224.0f * f->k, FIG_STROKE_HAIRLINE * f->k, 0.0f, FIG_PI * 2.0f, PC_EDGE, a); // figos-lint: allow

    fig_rrect(f, 42.0f, m->ch0, 382.0f, m->ch1 - m->ch0, 14.0f, PC_ROAD, a);   // figos-lint: allow
    pc_line(f, 58.0f, m->ch0, 408.0f, m->ch0, 0.8f, PC_EDGE, a);
    pc_line(f, 58.0f, m->ch1, 408.0f, m->ch1, 0.8f, PC_EDGE, a);
    float mid = (m->ch0 + m->ch1) / 2.0f;
    for (float x = 76.0f; x <= 392.0f; x += 44.0f) pc_line(f, x, mid - 5.0f, x + 18.0f, mid - 5.0f, 1.1f, PC_EDGE, a);

    for (int i = 0; i < m->nboxes; i++) {
        const pc_box_t *b = &m->boxes[i];
        if (b->kind == 1) pc_dashed_rrect(f, b->cx, b->cy, b->deg, b->w, b->h, 9.0f, PC_GOLD, a);
        else {
            pc_rrect_poly(f, b->cx, b->cy, b->deg, b->w, b->h, 9.0f, PC_NB, a);
            pc_neighbour_detail(f, b, a);
        }
    }
    pc_refs(f, a, m);
    for (float d0 = 0.0f; d0 < s_total[mode]; d0 += 11.0f) {
        pc_state_t p0, p1;
        pc_pose_at(mode, d0, &p0);
        pc_pose_at(mode, fminf(d0 + 5.0f, s_total[mode]), &p1);
        pc_line(f, p0.x, p0.y, p1.x, p1.y, 1.6f, PC_GOLD_DIM, a);
    }
}

static void pc_sight(const fig_xf_t *f, float a, const pc_state_t *s)
{
    float ex = s->x, ey = s->y;
    if (s->mirror == 'L') pc_rot(s->x, s->y, s->deg, 30.0f, -19.0f, &ex, &ey);
    else if (s->mirror == 'R') pc_rot(s->x, s->y, s->deg, 30.0f, 19.0f, &ex, &ey);
    float pulse = 0.55f + 0.45f * sinf(s_t * 50.0f);
    float rp = s->mirror == 'N' ? 2.8f : 3.4f + pulse * 1.4f;
    pc_dashed_line(f, ex, ey, s->mark_x, s->mark_y, 1.0f, PC_GOLD, a * 0.7f, 3.0f, 4.0f);
    float cx, cy;
    pc_map(f, s->mark_x, s->mark_y, &cx, &cy);
    fig_gfx_arc(cx, cy, rp * f->k, 1.4f * f->k, 0.0f, FIG_PI * 2.0f, PC_GOLD, a * (0.5f + 0.5f * pulse)); // figos-lint: allow
    pc_circle(f, s->mark_x, s->mark_y, 1.8f, PC_GOLD, a);
}

static void pc_gear(const fig_xf_t *f, float a, const pc_state_t *s)
{
    fig_rrect(f, 328.0f, 104.0f, 68.0f, 24.0f, 12.0f, PC_PILL, a);   // figos-lint: allow
    fig_rrect(f, 328.8f, 104.8f, 66.4f, 22.4f, 11.2f, PC_EDGE, a);   // figos-lint: allow
    fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, s->gear == 'D' ? "D" : "R", f, 346.0f, 116.0f,
                 s->gear == 'D' ? PC_TXT : PC_GOLD, a);
    const char *dir = "正";
    if (s->steer > 0.15f) dir = "右";
    else if (s->steer < -0.15f) dir = "左";
    fig_text_mid(&FIG_TYPE_CN_BODY_SMALL, dir, f, 374.0f, 116.0f, PC_DIM, a);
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
    pc_sight(f, a, &s);

    // Outer cycle arc: 12 o'clock clockwise, one full turn per 9 s loop, plus cue-segment ticks.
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
    for (int j = 0; j < m->nsegs - 1; j++) {
        float ang = a0 + FIG_PI * 2.0f * s_comp[s_mode][j].t1 / s_total[s_mode];
        float x0 = PC_C + 220.0f * cosf(ang), y0 = PC_C + 220.0f * sinf(ang);
        float x1 = PC_C + 228.0f * cosf(ang), y1 = PC_C + 228.0f * sinf(ang);
        pc_line(f, x0, y0, x1, y1, 1.4f, PC_DIM, a);
    }

    fig_rrect(f, 133.0f, 56.0f, 200.0f, 36.0f, 18.0f, PC_EDGE, a);           // figos-lint: allow
    fig_rrect(f, 133.8f, 56.8f, 198.4f, 34.4f, 17.2f, PC_PILL, a);           // figos-lint: allow
    fig_text_mid(&FIG_TYPE_CN_BODY_MEDIUM, m->name, f, PC_C, 74.0f, PC_TXT, a);
    pc_gear(f, a, &s);
    // Keep both hint lines inside the round glass: chord width shrinks rapidly near the bottom.
    fig_text_style_t cap_st = fig_text_scaled(&FIG_TYPE_CN_BODY_SMALL, 0.90f);
    fig_text_mid(&cap_st, s.cap, f, PC_C, 370.0f, PC_GOLD, a);
    float cue_w = fig_text_width(&FIG_TYPE_CN_BODY_SMALL, s.cue);
    float k = fminf(0.80f, 270.0f / fmaxf(cue_w, 1.0f));
    fig_text_style_t cue_st = fig_text_scaled(&FIG_TYPE_CN_BODY_SMALL, k);
    fig_text_mid(&cue_st, s.cue, f, PC_C, 392.0f, PC_DIM, a);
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
