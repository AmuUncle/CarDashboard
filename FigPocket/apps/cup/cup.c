// 水杯: gravity-driven liquid in a round glass, driven by FluidBox's IMU force model (PLAN-033 / HYC).
//
// Two fig_imu handles reproduce FluidBox's force separation with no edits to the OS or the QMI8658 driver:
//   - 1.2 Hz one-pole low pass -> steady gravity (temp/esp32-fluidbox-main/fluidbox/main/imu.c:142)
//   - cutoff 0 (raw)           -> shake = a - lp, gyro omega and alpha = d omega / dt
// Axis mapping is explicit: figOS screen axes (x right, y 12 o'clock, z out of glass) become FluidBox's
// simulation axes (x right, y down, z into case) as (x, -y, -z); two sign flips preserve the right-handed frame.
//
// Rendering is the hybrid route the user chose: a 36-vertex continuous liquid polygon (16 surface samples +
// 20 bottom arc, volume conserved by chord geometry) plus up to 12 splash droplets pushed by the SAME force
// set (gravity + shake + centrifugal / Euler / Coriolis from sim.c:666-708). Every frame is fully cleared and
// redrawn at 60 fps with fig_gfx_*; nothing outside apps/cup/ is touched.
//
// Design: docs/mockups/cup_ui.html (A glass of water / B black-gold cup of tea, switched by a short tap on
// the cup). Custom palette and pill button are approved deviations (figos-lint: allow, see allow.txt).
#include "cup.h"

#include <math.h>
#include <stdio.h>

#include "figos.h"

// ---- palette (RGB888 hex; figos-lint: allow — approved dual-skin mockup, not a fig_theme() scheme) ----
#define CUP_BG        fig_hex(0x050a10)   // figos-lint: allow
#define CUP_GLOW      fig_hex(0x16354a)   // figos-lint: allow
#define CUP_RIM       fig_hex(0x4b6f85)   // figos-lint: allow
#define CUP_MAIN      fig_hex(0x6cc4f5)   // figos-lint: allow
#define CUP_DEEP      fig_hex(0x1a7fb8)   // figos-lint: allow
#define CUP_FILL      fig_hex(0x23719d)   // figos-lint: allow — opaque premix of CUP_BG + CUP_DEEP@0.74 + CUP_MAIN@0.16
#define CUP_HI        fig_hex(0xb8e8ff)   // figos-lint: allow
#define CUP_BUBBLE    fig_hex(0xd4f4ff)   // figos-lint: allow
#define CUP_BTN       fig_hex(0x11212e)   // figos-lint: allow
#define CUP_BTN_TOP   fig_hex(0x1d3648)   // figos-lint: allow
#define CUP_BTN_INK   fig_hex(0xcfeaff)   // figos-lint: allow
#define CUP_TXT       fig_hex(0xf5f5f7)   // figos-lint: allow
#define CUP_DIM       fig_hex(0x6f6f78)   // figos-lint: allow
#define CUP_RING      fig_hex(0x25252d)   // figos-lint: allow

#define TEA_BG        fig_hex(0x050403)   // figos-lint: allow
#define TEA_GLOW      fig_hex(0x3b2a0c)   // figos-lint: allow
#define TEA_RIM       fig_hex(0x7c5a20)   // figos-lint: allow
#define TEA_MAIN      fig_hex(0xf5b942)   // figos-lint: allow
#define TEA_DEEP      fig_hex(0xb87214)   // figos-lint: allow
#define TEA_FILL      fig_hex(0xa96e19)   // figos-lint: allow — opaque premix of TEA_BG + TEA_DEEP@0.84 + TEA_MAIN@0.16
#define TEA_HI        fig_hex(0xffd98a)   // figos-lint: allow
#define TEA_LEAF      fig_hex(0x6b3610)   // figos-lint: allow
#define TEA_BTN_TOP   fig_hex(0xffd17a)   // figos-lint: allow
#define TEA_BTN_BOT   fig_hex(0xf2a92b)   // figos-lint: allow
#define TEA_BTN_INK   fig_hex(0x2a1900)   // figos-lint: allow
#define TEA_DIM       fig_hex(0x9a7a42)   // figos-lint: allow

// ---- geometry, force and integration constants ----
#define C             233.0f
#define R_IN          150.0f
#define R_OUT         158.0f
#define N_SURF        16
#define N_ARC         20
#define MAX_DROPS     12
#define FIXED_DT      (1.0f / 120.0f)
#define MAX_SUBSTEPS  8
#define GRAVITY_LP_HZ 1.2f
#define ANGLE_LP_HZ   1.2f          // extra one-pole on gravity angle: keeps a held tilt quiet
#define GRAVITY_GAIN  2.2f
#define SHAKE_GAIN    1.6f
#define ROTATION_GAIN 1.0f
#define PX_PER_METER  12677.0f
#define GRAVITY_MPS2  9.81f
#define DROP_SCALE    0.01f
#define SPRING_W      12.0f         // ~1.9 Hz slosh: brisker, less damped than a slow tilt meter
#define SPRING_Z      0.18f
#define TILT_LIMIT    0.78539816f   // +-45 deg
#define DEG2RAD       0.01745329252f
#define RAD2DEG       57.295779513f
#define TARGET_DEADZONE  0.0061f    // ~0.35 deg: attitude updates while active
#define UNLOCK_ANGLE     0.035f     // ~2 deg: hysteresis that wakes a locked, motionless cup
#define DISPLAY_DEADZONE 0.08f      // 0.1 deg readout quantisation
#define SHAKE_FLOOR      0.22f      // g of raw-vs-LP noise below which the cup can settle
#define TORQUE_FLOOR     8.0f       // rad/s^2 of slosh torque ignored as sensor noise
#define SHAKE_TORQUE_GAIN 90.0f     // direct inertial kick: raw-vs-LP shake slams the liquid NOW
#define SHAKE_TORQUE_LIMIT 120.0f   // rad/s^2 cap, keeps violent shaking lively but bounded
#define ALPHA_FLOOR      2.0f       // rad/s^2 of gyro difference noise
#define GRAV_PLANAR_FLOOR 0.010f    // normalised gravity in-plane magnitude (~0.57 deg): below this atan2 is noise
#define RIPPLE_A1_CAP    32.0f      // px: big rolling wave on a hard shake
#define RIPPLE_A2_CAP    14.0f      // px: short choppy second mode
#define RIPPLE_TAU1      0.70f      // s
#define RIPPLE_TAU2      0.45f      // s
#define QUIET_A1         0.35f      // sub-pixel residual wave treated as at rest
#define QUIET_A2         0.15f
#define QUIET_VEL        0.030f     // rad/s
#define QUIET_ERR        0.010f     // rad
#define DROP_TRIGGER     0.30f      // g
#define DROP_COOLDOWN    0.10f      // s
#define ANGLE_LP_K       0.06146f    // 1 - exp(-2*pi*1.2/120)

#define CN_STYLE(var, px)  fig_text_style_t var = fig_text_scaled(&FIG_TYPE_CN_BODY_MEDIUM, (px) / 28.0f)
#define LAT_STYLE(var, px) fig_text_style_t var = fig_text_scaled(&FIG_TYPE_BODY_MEDIUM, (px) / 28.0f)

static const fig_screen_t MAIN;

typedef struct {
    float g[3];       // sim axes: px/s^2 scaled (gravity reaction inverted + shake pseudo-force)
    float w[3];       // rad/s
    float a[3];       // rad/s^2
} forces_t;

typedef struct {
    float x, y;       // sim axes relative to cup centre (y down)
    float vx, vy;
    float life;
} drop_t;

static int     s_hG = -1, s_hR = -1;
static bool    s_have;
static double  s_prevT = -1;
static float   s_prevOmega[3];
static forces_t s_F;
static float   s_lp[3], s_raw[3]; // latest low-passed and raw six-axis samples in sim axes
static float   s_acc;
static float   s_theta;            // liquid angle relative to screen (rad, sim axes)
static float   s_thetaVel;
static float   s_target;           // world-level target after zero calibration
static float   s_gAngLP;           // low-passed gravity angle before zero calibration
static bool    s_locked;           // full-rest latch: blocks sensor-noise wakeups until a real move
static float   s_zero;             // level calibration offset
static float   s_bodyDeg;          // displayed body tilt (deg)
static float   s_swayDeg;          // displayed inertial sway (deg)
static float   s_amp1, s_amp2, s_phase;
static float   s_level = 0.55f;
static float   s_dragLevel;
static float   s_dropCooldown;
static float   s_shakeG;           // |a_raw - lp| in g
static drop_t  s_drops[MAX_DROPS];
static uint32_t s_rng = 0x2545F491u;
static int     s_skin;             // 0 = glass water, 1 = black-gold tea
static bool    s_calToast;
static double  s_calAt = -1;

static uint32_t rnd(void) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_rng; }
static float rndUnit(void) { return (float)(rnd() & 0xFFFF) / 32768.0f - 1.0f; }

// ===========================================================================
// FluidBox IMU force model (imu.c:105-191 + sim.c:666-708), screen -> sim axes
// ===========================================================================
static void rotAccel(const forces_t *F, const float r[3], const float v[3], float out[3])
{
    const float wx = F->w[0], wy = F->w[1], wz = F->w[2];
    const float ax = F->a[0], ay = F->a[1], az = F->a[2];
    const float w2 = wx * wx + wy * wy + wz * wz;
    const float wdotr = wx * r[0] + wy * r[1] + wz * r[2];
    // centrifugal: |w|^2 * r - w * (w.r); Euler: -alpha x r; Coriolis: -2 w x v
    out[0] = ROTATION_GAIN * (r[0] * w2 - wx * wdotr - (ay * r[2] - az * r[1]) - 2.0f * (wy * v[2] - wz * v[1]));
    out[1] = ROTATION_GAIN * (r[1] * w2 - wy * wdotr - (az * r[0] - ax * r[2]) - 2.0f * (wz * v[0] - wx * v[2]));
    out[2] = ROTATION_GAIN * (r[2] * w2 - wz * wdotr - (ax * r[1] - ay * r[0]) - 2.0f * (wx * v[1] - wy * v[0]));
}

static void readForces(void)
{
    fig_imu_t mg, mr;
    if (!fig_imu_get(s_hG, &mg)) return;
    const bool hasR = fig_imu_get(s_hR, &mr);
    // figOS (x right, y 12 o'clock, z out) -> FluidBox sim (x right, y down, z into case)
    s_lp[0]  = mg.ax;  s_lp[1]  = -mg.ay;  s_lp[2]  = -mg.az;
    s_raw[0] = hasR ? mr.ax : mg.ax;
    s_raw[1] = hasR ? -mr.ay : -mg.ay;
    s_raw[2] = hasR ? -mr.az : -mg.az;

    float dx = -s_lp[0], dy = -s_lp[1], dz = -s_lp[2];  // the accelerometer reads the reaction to gravity
    const float mag = sqrtf(dx * dx + dy * dy + dz * dz);
    if (mag > 0.5f) { dx /= mag; dy /= mag; dz /= mag; }
    else { dx = 0.0f; dy = 1.0f; dz = 0.0f; }           // free fall: keep liquid toward the bottom

    const float sx = s_raw[0] - s_lp[0], sy = s_raw[1] - s_lp[1], sz = s_raw[2] - s_lp[2];
    s_shakeG = sqrtf(sx * sx + sy * sy + sz * sz);
    const float gpx = GRAVITY_GAIN * GRAVITY_MPS2 * PX_PER_METER;
    const float spx = SHAKE_GAIN * PX_PER_METER;
    s_F.g[0] = dx * gpx - sx * spx;
    s_F.g[1] = dy * gpx - sy * spx;
    s_F.g[2] = dz * gpx - sz * spx;

    const float gr[3] = { hasR ? mr.gx : mg.gx, hasR ? -mr.gy : -mg.gy, hasR ? -mr.gz : -mg.gz };
    if (s_prevT > 0 && mg.t > s_prevT + 1e-6) {
        float dt = (float)(mg.t - s_prevT);
        if (dt > 0.25f) dt = 0.25f;
        const float w[3] = { gr[0] * DEG2RAD, gr[1] * DEG2RAD, gr[2] * DEG2RAD };
        for (int i = 0; i < 3; i++) {
            float al = (w[i] - s_prevOmega[i]) / dt;
            if (fabsf(al) < ALPHA_FLOOR) al = 0.0f;
            if (al > 200.0f) al = 200.0f;
            if (al < -200.0f) al = -200.0f;
            s_F.a[i] = al;
            s_prevOmega[i] = w[i];
        }
        s_prevT = mg.t;
    } else if (s_prevT < 0) {
        s_prevT = mg.t;
        for (int i = 0; i < 3; i++) { s_prevOmega[i] = gr[i] * DEG2RAD; s_F.a[i] = 0; }
    }
    s_F.w[0] = gr[0] * DEG2RAD;
    s_F.w[1] = gr[1] * DEG2RAD;
    s_F.w[2] = gr[2] * DEG2RAD;
}

static void spawnDrops(float px, float py, float nx, float ny, float tx, float ty, float half)
{
    int n = s_shakeG > 1.6f ? 3 : s_shakeG > 0.9f ? 2 : 1;
    for (int k = 0; k < n; k++) {
        int slot = -1;
        for (int i = 0; i < MAX_DROPS; i++) if (s_drops[i].life <= 0) { slot = i; break; }
        if (slot < 0) return;
        const float u = rndUnit() * 0.72f;
        const float kick = fminf(1400.0f, s_shakeG * 560.0f + fabsf(s_thetaVel) * 110.0f);
        drop_t *d = &s_drops[slot];
        d->x = px + tx * half * u - nx * 3.0f;
        d->y = py + ty * half * u - ny * 3.0f;
        d->vx = tx * s_thetaVel * half * 0.45f - nx * kick + rndUnit() * 60.0f;
        d->vy = ty * s_thetaVel * half * 0.45f - ny * kick + rndUnit() * 60.0f;
        d->life = 0.55f + 0.25f * rndUnit();
    }
}

static void tick(float h)
{
    readForces();
    // Gravity angle uses only the low-passed gravity direction: shake must NOT corrupt the world-level
    // reference, otherwise hard shakes fight the level and flatten the response.
    // Normalised planar magnitude keeps the noise floor independent of GRAVITY_GAIN; continuous +-45 deg
    // clamp via max(|dx|,|dy|) avoids the +45/-45 jump that used to wake the frame loop at steep tilts.
    const float dx = -s_lp[0], dy = -s_lp[1];
    const float denom = fmaxf(fmaxf(fabsf(dx), fabsf(dy)), 1e-6f);
    const float raw = sqrtf(dx * dx + dy * dy) < GRAV_PLANAR_FLOOR
                      ? 0.0f : atan2f(-dx, denom);
    s_gAngLP += ANGLE_LP_K * (raw - s_gAngLP);

    const float d = (1.0f - 2.0f * s_level) * R_IN;
    const float nx = -sinf(s_theta), ny = cosf(s_theta);
    const float tx = cosf(s_theta), ty = sinf(s_theta);
    const float half = sqrtf(fmaxf(0.0f, R_IN * R_IN - d * d));
    const float px = nx * d, py = ny * d;               // sim coordinates relative to cup centre

    // FluidBox rotating-frame pseudo-force (centrifugal / Euler / Coriolis) plus a direct inertial kick
    // from raw-vs-LP shake projected onto the surface tangent. This is what makes a hard flick slosh.
    const float r[3] = { px, py, 0 };
    const float v[3] = { tx * s_thetaVel * half * 0.5f, ty * s_thetaVel * half * 0.5f, 0 };
    float rot[3];
    rotAccel(&s_F, r, v, rot);
    const float rotTau = (rot[0] * tx + rot[1] * ty) / 90.0f;
    const float sx = s_raw[0] - s_lp[0], sy = s_raw[1] - s_lp[1];
    float tau = rotTau + (sx * tx + sy * ty) * SHAKE_TORQUE_GAIN;
    if (tau > SHAKE_TORQUE_LIMIT) tau = SHAKE_TORQUE_LIMIT;
    if (tau < -SHAKE_TORQUE_LIMIT) tau = -SHAKE_TORQUE_LIMIT;

    const float shakeEff  = s_shakeG > SHAKE_FLOOR ? s_shakeG - SHAKE_FLOOR : 0.0f;
    const float torqueEff = fabsf(tau) > TORQUE_FLOOR ? fabsf(tau) - TORQUE_FLOOR : 0.0f;

    // Full-rest latch: once the slosh and ripple have decayed, freeze the liquid until a REAL move
    // (>2 deg tilt change or above-floor shake/torque). Gyro noise is already rejected by ALPHA_FLOOR
    // and TORQUE_FLOOR through rotTau; a separate spin gate would wake a still wrist on gyro bias.
    s_dropCooldown -= h;
    if (s_locked && (fabsf(s_gAngLP - s_target) > UNLOCK_ANGLE ||
                     shakeEff > 0.0f || torqueEff > 0.0f)) {
        s_locked = false;
    }
    if (s_locked) return;

    const float want = s_gAngLP - s_zero;
    const float wantC = want > TILT_LIMIT ? TILT_LIMIT : want < -TILT_LIMIT ? -TILT_LIMIT : want;
    if (fabsf(wantC - s_target) >= TARGET_DEADZONE) s_target = wantC;
    const float body = (s_gAngLP - s_zero) * -RAD2DEG;
    if (fabsf(body - s_bodyDeg) >= DISPLAY_DEADZONE) s_bodyDeg = body;

    const float acc = SPRING_W * SPRING_W * (s_target - s_theta)
                    - 2.0f * SPRING_Z * SPRING_W * s_thetaVel + tau;
    s_thetaVel += acc * h;
    s_theta += s_thetaVel * h;

    // Rolling primary wave + choppy second mode, excited by shake and slosh torque.
    s_amp1 = fminf(RIPPLE_A1_CAP, s_amp1 + (shakeEff * 6.0f + torqueEff * 0.08f) * h * 12.0f);
    s_amp2 = fminf(RIPPLE_A2_CAP, s_amp2 + (shakeEff * 3.0f + torqueEff * 0.04f) * h * 10.0f);
    s_amp1 *= expf(-h / RIPPLE_TAU1);
    s_amp2 *= expf(-h / RIPPLE_TAU2);
    const float sway = (s_theta - s_target) * RAD2DEG;
    if (fabsf(sway - s_swayDeg) >= DISPLAY_DEADZONE) s_swayDeg = sway;

    const bool quiet = s_amp1 < QUIET_A1 && s_amp2 < QUIET_A2 &&
                       fabsf(s_thetaVel) < QUIET_VEL && fabsf(s_target - s_theta) < QUIET_ERR &&
                       shakeEff <= 0.0f && torqueEff <= 0.0f;
    if (quiet) {
        s_theta = s_target;
        s_thetaVel = 0.0f;
        s_amp1 = 0.0f;
        s_amp2 = 0.0f;
        s_swayDeg = 0.0f;
        s_locked = true;
    } else {
        s_phase += h * 16.0f;
    }

    if (s_shakeG > DROP_TRIGGER && s_dropCooldown <= 0.0f) {
        spawnDrops(px, py, nx, ny, tx, ty, half);
        s_dropCooldown = DROP_COOLDOWN;
    }

    // droplets: same gravity + shake + rotating-frame pseudo-forces as FluidBox's sim.c
    for (int i = 0; i < MAX_DROPS; i++) {
        drop_t *dr = &s_drops[i];
        if (dr->life <= 0) continue;
        const float rr[3] = { dr->x, dr->y, 0 };
        const float vv[3] = { dr->vx, dr->vy, 0 };
        rotAccel(&s_F, rr, vv, rot);
        dr->vx += (rot[0] + DROP_SCALE * s_F.g[0]) * h;
        dr->vy += (rot[1] + DROP_SCALE * s_F.g[1]) * h;
        dr->x += dr->vx * h;
        dr->y += dr->vy * h;
        dr->life -= h;

        const float rad = hypotf(dr->x, dr->y);
        const float lim = R_IN - 4.0f;
        if (rad > lim && rad > 0.001f) {
            const float ux = dr->x / rad, uy = dr->y / rad;
            dr->x = ux * lim; dr->y = uy * lim;
            const float vn = dr->vx * ux + dr->vy * uy;
            if (vn > 0) {
                const float keep = vn * (1.0f - 0.96f);
                dr->vx = dr->vx * 0.96f - (vn + 0.25f * vn) * ux + keep * ux;
                dr->vy = dr->vy * 0.96f - (vn + 0.25f * vn) * uy + keep * uy;
            }
        }
        // back into the liquid: die and feed a small ripple
        if ((dr->x - px) * nx + (dr->y - py) * ny > 2.0f) {
            dr->life = 0;
            s_amp2 = fminf(RIPPLE_A2_CAP, s_amp2 + 1.4f);
        }
    }
}

static void step(float dt)
{
    if (dt > 0.1f) dt = 0.1f;
    s_acc += dt;
    int n = 0;
    while (s_acc >= FIXED_DT && n < MAX_SUBSTEPS) { tick(FIXED_DT); s_acc -= FIXED_DT; n++; }
    if (n == MAX_SUBSTEPS) s_acc = 0;
    if (s_calToast && fig_now() - s_calAt > 1.2) s_calToast = false;
}

// ===========================================================================
// Drawing — 466 reference space, every frame fully cleared and redrawn
// ===========================================================================
static void drawBackdrop(const fig_xf_t *f, float a, bool tea)
{
    const fig_color_t bg  = tea ? TEA_BG  : CUP_BG;
    const fig_color_t rim = tea ? TEA_RIM : CUP_RIM;
    // One opaque cup well instead of three full-panel translucent glow discs + an alpha well.
    // Only the wall rim remains as a full arc: the two hairline rings were invisible on the AMOLED
    // but each walked all 466 rows of circ_row() on the board.
    fig_gfx_fill_circle(FIG_X(f, C), FIG_Y(f, C), R_IN * f->k, bg, a);  // figos-lint: allow
    fig_gfx_arc(FIG_X(f, C), FIG_Y(f, C), R_OUT * f->k, 2.0f * f->k,  // figos-lint: allow
                0, 2 * FIG_PI, rim, a * 0.75f);
}

static void drawLiquid(const fig_xf_t *f, float a, bool tea)
{
    const fig_color_t hi   = tea ? TEA_HI   : CUP_HI;
    const fig_color_t fill = tea ? TEA_FILL : CUP_FILL;
    const float d = (1.0f - 2.0f * s_level) * R_IN;
    const float nx = -sinf(s_theta), ny = cosf(s_theta);
    const float tx = cosf(s_theta), ty = sinf(s_theta);
    const float half = sqrtf(fmaxf(0.0f, R_IN * R_IN - d * d));
    const float px = C + nx * d, py = C + ny * d;

    float surf[(N_SURF + 1) * 2];
    float poly[(N_SURF + 1 + N_ARC - 1) * 2];           // 36 vertices: stays on shapes.c's stack path (<=64)
    int k = 0;
    for (int i = 0; i <= N_SURF; i++) {
        const float u = -1.0f + 2.0f * i / N_SURF;
        const float w = s_amp1 * sinf(FIG_PI * (u + 1.0f) + s_phase)
                      + s_amp2 * sinf(2.0f * FIG_PI * (u + 1.0f) - 1.4f * s_phase);
        const float off = w * sinf(FIG_PI * i / N_SURF);  // 0 at both ends: keeps endpoints on the cup circle
        const float x = px + tx * half * u + nx * off;
        const float y = py + ty * half * u + ny * off;
        surf[2 * i] = FIG_X(f, x); surf[2 * i + 1] = FIG_Y(f, y);
        poly[k++] = surf[2 * i]; poly[k++] = surf[2 * i + 1];
    }
    const float ax = px - tx * half - C, ay = py - ty * half - C;   // left end, relative to centre
    const float bx = px + tx * half - C, by = py + ty * half - C;   // right end
    const float a0 = atan2f(by, bx), a1 = atan2f(ay, ax);
    float sweep = a1 - a0;
    while (sweep <= 0) sweep += 2.0f * FIG_PI;
    while (sweep > 2.0f * FIG_PI) sweep -= 2.0f * FIG_PI;
    for (int i = 1; i < N_ARC; i++) {
        const float ang = a0 + sweep * i / N_ARC;
        poly[k++] = FIG_X(f, C + R_IN * cosf(ang));
        poly[k++] = FIG_Y(f, C + R_IN * sinf(ang));
    }
    fig_gfx_fill_poly(poly, k / 2, fill, a);                            // figos-lint: allow
    fig_gfx_polyline(surf, N_SURF + 1, 2.4f * f->k, hi, a * 0.90f);    // figos-lint: allow
    for (int i = 3; i < N_SURF; i += 4) {
        fig_gfx_fill_circle(surf[2 * i], surf[2 * i + 1], 1.6f * f->k, hi, a * 0.65f);   // figos-lint: allow
    }

    if (tea) {
        const float lx = px - half * 0.42f, ly = py + 26.0f;
        fig_gfx_fill_ellipse(FIG_X(f, lx), FIG_Y(f, ly), 8.0f * f->k, 4.0f * f->k,  // figos-lint: allow
                             TEA_LEAF, a * 0.75f);
        fig_gfx_fill_ellipse(FIG_X(f, lx + 33.0f), FIG_Y(f, ly + 11.0f), 7.0f * f->k, 3.5f * f->k,  // figos-lint: allow
                             TEA_LEAF, a * 0.65f);
    } else {
        for (int i = 0; i < 5; i++) {
            const float bx2 = px - half * 0.60f + i * half * 0.32f;
            const float by2 = py + 24.0f + (i % 3) * 22.0f;
            fig_gfx_fill_circle(FIG_X(f, bx2), FIG_Y(f, by2), (2.0f + (i % 2)) * f->k,  // figos-lint: allow
                                CUP_BUBBLE, a * 0.48f);
        }
    }
}

static void drawDrops(const fig_xf_t *f, float a, bool tea)
{
    const fig_color_t hi = tea ? TEA_HI : CUP_HI;
    for (int i = 0; i < MAX_DROPS; i++) {
        const drop_t *d = &s_drops[i];
        if (d->life <= 0) continue;
        const float x = FIG_X(f, C + d->x), y = FIG_Y(f, C + d->y);
        const float r = (2.4f + 1.4f * fminf(1.0f, d->life)) * f->k;
        fig_gfx_fill_circle(x, y, r, hi, a * 0.88f);                              // figos-lint: allow
        fig_gfx_fill_circle(x - r * 0.28f, y - r * 0.28f, r * 0.38f,  // figos-lint: allow
                            tea ? TEA_BTN_TOP : CUP_BUBBLE, a * 0.75f);
    }
}

static void drawCupDetails(const fig_xf_t *f, float a, bool tea)
{
    const fig_color_t main = tea ? TEA_MAIN : CUP_MAIN;
    const fig_color_t hi   = tea ? TEA_HI   : CUP_HI;
    for (int i = -4; i <= 4; i++) {
        const float ang = FIG_PI / 2.0f + i * 0.16f;
        fig_gfx_line(FIG_X(f, C + cosf(ang) * (R_IN - 12.0f)), FIG_Y(f, C + sinf(ang) * (R_IN - 12.0f)),  // figos-lint: allow
                     FIG_X(f, C + cosf(ang) * (R_IN - 4.0f)),  FIG_Y(f, C + sinf(ang) * (R_IN - 4.0f)),
                     1.0f * f->k, main, a * 0.42f);
    }
    fig_gfx_arc(FIG_X(f, C), FIG_Y(f, C), (R_IN - 8.0f) * f->k, 3.0f * f->k,  // figos-lint: allow
                3.55f, 4.55f, hi, a * 0.42f);
    fig_gfx_arc(FIG_X(f, C), FIG_Y(f, C), (R_IN - 12.0f) * f->k, 2.0f * f->k,  // figos-lint: allow
                0.42f, 1.22f, hi, a * 0.18f);
}

static void drawHeader(const fig_xf_t *f, float a, bool tea)
{
    LAT_STYLE(kicker, 10.0f);
    fig_text_mid(&kicker, tea ? "GRAVITY · TEA" : "GRAVITY · LIQUID",
                 f, 233, 48, tea ? TEA_DIM : CUP_DIM, a);
    CN_STYLE(title, 27.0f);
    fig_text_mid(&title, tea ? "一 杯 茶" : "水 杯", f, 233, 80,
                 tea ? TEA_HI : CUP_TXT, a);
    fig_gfx_line(FIG_X(f, 200), FIG_Y(f, 100), FIG_X(f, 266), FIG_Y(f, 100),  // figos-lint: allow
                 1.0f * f->k, tea ? TEA_MAIN : CUP_MAIN, a * 0.80f);
}

static void drawReadout(const fig_xf_t *f, float a, bool tea)
{
    CN_STYLE(cn, 11.0f);
    LAT_STYLE(num, 11.0f);
    const fig_color_t dim = tea ? TEA_DIM : CUP_DIM;
    const fig_color_t val = tea ? TEA_MAIN : CUP_TXT;
    char buf[24];
    snprintf(buf, sizeof buf, "%+.1f\xc2\xb0", s_bodyDeg);
    const float w0 = fig_text_width(&cn, "车身 ");
    const float w1 = fig_text_width(&num, buf);
    const float w2 = fig_text_width(&cn, " · 液面 ");
    snprintf(buf, sizeof buf, "%+.1f\xc2\xb0", s_swayDeg);
    const float w3 = fig_text_width(&num, buf);
    float x = 233.0f - (w0 + w1 + w2 + w3) / 2.0f;
    fig_text(&cn,  "车身 ", f, x, 338, dim, a); x += w0;
    snprintf(buf, sizeof buf, "%+.1f\xc2\xb0", s_bodyDeg);
    fig_text(&num, buf, f, x, 338, val, a); x += w1;
    fig_text(&cn,  " · 液面 ", f, x, 338, dim, a); x += w2;
    snprintf(buf, sizeof buf, "%+.1f\xc2\xb0", s_swayDeg);
    fig_text(&num, buf, f, x, 338, val, a);
}

static void drawButton(const fig_xf_t *f, float a, bool tea)
{
    // Approved mockup pill (figos-lint: allow); not the OS EdgeButton so the exact two-skin styling is kept.
    fig_gfx_fill_rrect(FIG_X(f, 123), FIG_Y(f, 378), 220 * f->k, 44 * f->k, 22 * f->k,  // figos-lint: allow
                       tea ? TEA_BTN_BOT : CUP_BTN, a);
    fig_gfx_fill_rrect(FIG_X(f, 124), FIG_Y(f, 379), 218 * f->k, 20 * f->k, 20 * f->k,  // figos-lint: allow
                       tea ? TEA_BTN_TOP : CUP_BTN_TOP, a);
    CN_STYLE(label, 15.0f);
    fig_text_mid(&label, s_calToast ? "已校准水平" : "校准水平", f, 233, 400,
                 tea ? TEA_BTN_INK : CUP_BTN_INK, a);
}

static void draw(const fig_xf_t *f, float a)
{
    const bool tea = (s_skin == 1);
    drawBackdrop(f, a, tea);
    drawLiquid(f, a, tea);
    drawDrops(f, a, tea);
    drawCupDetails(f, a, tea);
    drawHeader(f, a, tea);
    drawReadout(f, a, tea);
    drawButton(f, a, tea);
}

// ===========================================================================
// Interaction & lifecycle
// ===========================================================================
static bool inButton(float x, float y) { return x >= 118 && x <= 348 && y >= 376 && y <= 424; }
static bool inCup(float x, float y) { return (x - C) * (x - C) + (y - C) * (y - C) <= R_IN * R_IN; }

static void tap(float x, float y)
{
    if (inButton(x, y)) {
        s_zero = s_gAngLP;
        s_target = 0.0f;
        s_thetaVel = 0.0f;
        s_amp1 = fminf(RIPPLE_A1_CAP, s_amp1 + 4.0f);
        s_locked = false;
        s_calToast = true;
        s_calAt = fig_now();
        fig_sfx(FIG_SFX_CLICK);
        return;
    }
    if (inCup(x, y)) {
        s_skin ^= 1;
        fig_sfx(FIG_SFX_CLICK);
    }
}

static bool drag(int phase, int axis, float dx, float dy, float v)
{
    (void)dx; (void)v;
    if (axis != 1) return false;                       // horizontal swipes stay with the OS (right = back)
    if (phase == FIG_DRAG_BEGIN) { s_dragLevel = s_level; return true; }
    if (phase == FIG_DRAG_MOVE) {
        s_level = s_dragLevel - dy / 280.0f;           // drag up = more water
        if (s_level < 0.30f) s_level = 0.30f;
        if (s_level > 0.75f) s_level = 0.75f;
    }
    return false;
}

static void sensor_follow(void)
{
    const bool want = fig_nav_top() == &MAIN && !fig_locked();
    if (want && s_hG < 0) {
        s_hG = fig_imu_start(&CUP_APP, 60, GRAVITY_LP_HZ);
        s_hR = fig_imu_start(&CUP_APP, 60, 0.0f);
        s_prevT = -1;
        s_have = true;
    }
    if (!want && s_hG >= 0) {
        fig_imu_stop(s_hG);
        if (s_hR >= 0) fig_imu_stop(s_hR);
        s_hG = s_hR = -1;
        s_have = false;
    }
    fig_screen_keep_on(&CUP_APP, want);
}

static void on_frame(float dt) { (void)dt; sensor_follow(); }
static void on_lock(void)
{
    if (s_hG >= 0) {
        fig_imu_stop(s_hG);
        if (s_hR >= 0) fig_imu_stop(s_hR);
        s_hG = s_hR = -1;
        s_have = false;
    }
}
static void on_open(void)
{
    if (!s_have) { s_have = true; sensor_follow(); }
    if (fig_nav_has(&MAIN)) fig_nav_jump(NULL);
    fig_nav_push(&MAIN, FIG_ENTER_PUSH);
}

static const fig_screen_t MAIN = {
    .name = "cup", .app = &CUP_APP,
    .step = step, .draw = draw, .tap = tap, .drag = drag,
};

extern const fig_app_icon_t CUP_ICON;   // cup_icon.c (res/icons/water.png)
const fig_app_t CUP_APP = {
    .icon_image = &CUP_ICON,
    .id = "cup", .name = "水杯", .seed = 0xF5B942,
    .on_open = on_open, .on_frame = on_frame, .on_lock = on_lock,
};
