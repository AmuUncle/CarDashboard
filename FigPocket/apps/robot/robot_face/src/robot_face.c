/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* The face: state, the emotion, state and activity layers, step physics and the frame. Mirrors
 * js/robot-face.js line by line; tests/cross keeps them in sync. */
#include <string.h>
#include "face_draw.h"
#include "face_model.h"
#include "face_noise.h"

#define NELEM(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* Level 0..1 and a V-A coordinate in [-1, 1]; NaN -> 0 */
static float level(float x) { return x > 0 ? (x < 1 ? x : 1) : 0; }
static float unit(float x) { return x == x ? face_clamp(x, -1, 1) : 0; }

/* Smoothing is defined for a step of 1/fps; for step h it keeps the same time constant */
static float smoothing(float alpha, float h) { return 1 - powf(1 - alpha, h * FACE_P.display.fps); }

static bool replacing(const face_t *f) { return FACE_STATE_DEFS[f->state].replaces != 0; }
/* The activity is visible only at rest; replacing states and "speaking" hide it */
const face_layer_t *face_shown(const face_t *f)
{
    if (replacing(f)) return &f->st;
    return f->state == FACE_STATE_IDLE && f->act.def ? &f->act : &f->emo;
}
static face_layer_t *shown(face_t *f) { return (face_layer_t *)face_shown(f); }

static face_layer_t make_layer(const face_def_t *def, int id, float v, float a)
{
    face_layer_t l;
    l.def = def;
    l.id = (int16_t)id;
    l.va[0] = v;
    l.va[1] = a;
    l.overlays = def ? def->overlays : 0;
    l.motion = def ? def->motion : FACE_MOTION_VA;
    l.gaze = def ? def->gaze : FACE_GAZE_NONE;
    return l;
}

/* Show a layer: eye and V-A targets, shape change via closing the eye */
static void apply(face_t *f, const face_layer_t *l)
{
    f->layer_start = f->t;
    f->va_target[0] = l->va[0];
    f->va_target[1] = l->va[1];
    for (int s = 0; s < 2; s++) {
        face_eye_t n;
        face_eye_target(l->def, l->va[0], l->va[1], s ? 1 : -1, &n);
        face_trans_t *tr = &f->trans[s];
        uint8_t pending = tr->active && !tr->swapped ? tr->to : f->cur[s].shape;
        if (n.shape != pending) {
            tr->start = f->t;
            tr->to = n.shape;
            tr->swapped = 0;
            tr->active = 1;
        }
        f->tgt[s] = n;
    }
}

/* After a layer change: show the face if the shown layer changed or is
 * the changed layer itself (prev is the layer shown before, changed is the changed layer) */
static void refresh(face_t *f, const face_layer_t *prev, const face_layer_t *changed)
{
    face_layer_t *s = shown(f);
    if (s != prev || s == changed) apply(f, s);
}

face_options_t face_default_options(void)
{
    face_options_t o = { true, true, true, true, true, 1.0f };
    return o;
}

void face_init_time(face_t *f, uint32_t seed, double t0)
{
    /* Time starts at 0 or later: a step index taken modulo n (grawlix symbol, cloud picture)
     * must not be negative, and NaN would never advance. Anything else starts at 0 */
    if (!(isfinite(t0) && t0 > 0)) t0 = 0;
    memset(f, 0, sizeof *f);
    face_rng_init(&f->rng, seed);
    f->opts = face_default_options();
    f->t = f->layer_start = t0;
    f->state = FACE_STATE_IDLE;
    const face_def_t *n = &FACE_EMOTION_DEFS[FACE_EMO_NEUTRAL];
    f->emo = make_layer(n, FACE_EMO_NEUTRAL, n->va[0], n->va[1]);
    /* The initial face is in place at once, without animation */
    for (int s = 0; s < 2; s++) face_eye_target(n, n->va[0], n->va[1], s ? 1 : -1, &f->cur[s]);
    apply(f, &f->emo);
    f->va[0] = f->va_target[0];
    f->va[1] = f->va_target[1];
    f->next_blink = t0 + (double)FACE_P.blink.first;
    f->blink_at = -(double)INFINITY;
    f->next_glance = t0 + (double)FACE_P.saccades.first;
    f->glance_until = t0;
    f->depth[0] = f->depth[1] = 1;
    f->jit[0] = f->jit[1] = 0.5f; /* middle of [0, 1): no jitter until the first step */
}

void face_init(face_t *f, uint32_t seed) { face_init_time(f, seed, 0.0); }

void face_set_options(face_t *f, const face_options_t *o)
{
    float ms = f->opts.motion_scale;
    f->opts = *o;
    f->opts.motion_scale = isfinite(o->motion_scale) ? face_max2(0, o->motion_scale) : ms;
}

void face_set_emotion_va(face_t *f, face_emotion_t e, float v, float a)
{
    if ((unsigned)e >= FACE_EMO_COUNT) return;
    const face_layer_t *prev = shown(f);
    f->emo = make_layer(&FACE_EMOTION_DEFS[e], e, unit(v), unit(a));
    refresh(f, prev, &f->emo);
}

void face_set_emotion(face_t *f, face_emotion_t e)
{
    if ((unsigned)e >= FACE_EMO_COUNT) return;
    face_set_emotion_va(f, e, FACE_EMOTION_DEFS[e].va[0], FACE_EMOTION_DEFS[e].va[1]);
}

bool face_set_emotion_name(face_t *f, const char *name)
{
    face_emotion_t e;
    if (!face_emotion_from_name(name, &e)) return false;
    face_set_emotion(f, e);
    return true;
}

/* Overlays and motion are reset only when arriving from another face;
 * repeated calls (dragging a point) keep them */
void face_set_va(face_t *f, float v, float a)
{
    bool fresh = f->emo.id != -1;
    const face_layer_t *prev = shown(f);
    face_layer_t l = make_layer(NULL, -1, unit(v), unit(a));
    if (!fresh) {
        l.overlays = f->emo.overlays;
        l.motion = f->emo.motion;
    }
    f->emo = l;
    refresh(f, prev, &f->emo);
}

void face_set_state(face_t *f, face_state_t s)
{
    if ((unsigned)s >= FACE_STATE_COUNT || s == f->state) return;
    const face_layer_t *prev = shown(f);
    const face_def_t *d = &FACE_STATE_DEFS[s];
    f->state = (uint8_t)s;
    if (d->replaces) f->st = make_layer(d, s, unit(d->va[0]), unit(d->va[1]));
    refresh(f, prev, d->replaces ? &f->st : NULL);
}

void face_set_activity(face_t *f, face_activity_t a)
{
    if ((unsigned)a >= FACE_ACT_COUNT) return;
    if (a == (f->act.def ? (face_activity_t)f->act.id : FACE_ACT_NONE)) return;
    const face_layer_t *prev = shown(f);
    if (a == FACE_ACT_NONE) {
        memset(&f->act, 0, sizeof f->act);
    } else {
        const face_def_t *d = &FACE_ACTIVITY_DEFS[a];
        f->act = make_layer(d, a, unit(d->va[0]), unit(d->va[1]));
    }
    refresh(f, prev, a == FACE_ACT_NONE ? NULL : &f->act);
}

bool face_set_activity_name(face_t *f, const char *name)
{
    face_activity_t a;
    if (!face_activity_from_name(name, &a)) return false;
    face_set_activity(f, a);
    return true;
}

void face_set_speech_level(face_t *f, float x) { f->speech = level(x); }
void face_set_mic_level(face_t *f, float x) { f->mic_target = level(x); }
void face_set_overlays(face_t *f, uint32_t mask) { shown(f)->overlays = mask & FACE_OV_ALL; }

void face_set_motion(face_t *f, face_motion_t m)
{
    if ((unsigned)m >= FACE_MOTION_COUNT) return;
    shown(f)->motion = (uint8_t)m;
    f->layer_start = f->t;
}

static void spring_step(face_eye_t *c, face_eye_t *v, const face_eye_t *g, float h, float k, float z)
{
    float damp = 2 * sqrtf(k) * z;
    for (int i = 0; i < E_COUNT; i++) {
        float acc = k * (g->p[i] - c->p[i]) - damp * v->p[i];
        v->p[i] += acc * h;
        c->p[i] += v->p[i] * h;
    }
}

/* One physics step. Random numbers are drawn in the same order as in JS:
 * blink, saccade, then always two jitter numbers */
static void substep(face_t *f, float h)
{
    const face_p_blink_t *B = &FACE_P.blink;
    const face_p_saccades_t *S = &FACE_P.saccades;
    f->t += (double)h;
    float k1 = smoothing(FACE_P.va.smooth, h);
    f->va[0] += (f->va_target[0] - f->va[0]) * k1;
    f->va[1] += (f->va_target[1] - f->va[1]) * k1;

    if (f->opts.blink && f->t >= f->next_blink) {
        f->blink_at = f->t;
        bool lead_l = face_rng_float(&f->rng) < B->lead_p;
        f->depth[0] = f->depth[1] = 1;
        if (f->opts.asym) {
            float d = B->asym_depth[0] + face_rng_float(&f->rng) * B->asym_depth[1];
            f->depth[lead_l ? 1 : 0] = d;
        }
        if (f->double_blink) {
            f->double_blink = 0;
            f->next_blink = f->t + (double)(B->after_double[0] + face_rng_float(&f->rng) * B->after_double[1]);
        } else if (face_rng_float(&f->rng) < B->double_p) {
            f->double_blink = 1;
            f->next_blink = f->t + (double)B->double_gap;
        } else {
            float gap = (B->interval[0] + face_rng_float(&f->rng) * B->interval[1]) *
                        (1 - B->sleepy_rarer * face_pos(-f->va[1]));
            f->next_blink = f->t + (double)gap;
        }
    }

    /* A layer's own gaze (activity, eye roll) or a gaze from a feature cancels saccades */
    const face_layer_t *lay = shown(f);
    const face_def_t *def = lay->def;
    face_gaze_out_t gz;
    face_gaze_at(lay->gaze, f->t, f->t - f->layer_start, &gz);
    bool own_look = gz.own || (def && ((def->sig.has_look_x && def->sig.look_x != 0) ||
                                       (def->sig.has_look_y && def->sig.look_y != 0)));
    float *lk = f->look;
    if (f->opts.blink && !own_look && f->t >= f->next_glance) {
        const float *spot = S->spots[face_rng_below(&f->rng, (uint32_t)NELEM(S->spots))];
        lk[4] = spot[0];
        lk[5] = spot[1];
        f->glance_until = f->t + (double)(S->hold[0] + face_rng_float(&f->rng) * S->hold[1]);
        f->next_glance = f->glance_until +
                         (double)((S->interval[0] + face_rng_float(&f->rng) * S->interval[1]) * (1 - S->arousal * f->va[1]));
    }
    if (gz.own) {
        lk[4] = gz.x;
        lk[5] = gz.y;
    } else if (f->t >= f->glance_until || own_look || !f->opts.blink) {
        lk[4] = lk[5] = 0;
    }
    {
        float k = FACE_P.look.k, damp = 2 * sqrtf(k) * FACE_P.look.zeta;
        lk[2] += (k * (lk[4] - lk[0]) - damp * lk[2]) * h; lk[0] += lk[2] * h;
        lk[3] += (k * (lk[5] - lk[1]) - damp * lk[3]) * h; lk[1] += lk[3] * h;
    }

    /* Eye springs: stiffer when aroused, more damped when drowsy */
    const face_p_spring_t *SP = &FACE_P.spring;
    const face_p_shape_change_t *SC = &FACE_P.shape_change;
    float base = 1 + SP->k_a * f->va[1];
    float k = f->opts.arousal_springs ? SP->k * base * base : SP->k;
    float z = f->opts.arousal_springs ? SP->zeta + SP->zeta_sleepy * face_pos(-f->va[1]) : SP->zeta;
    int sub = (int)SP->substeps;
    for (int s = 0; s < 2; s++) {
        for (int i = 0; i < sub; i++) spring_step(&f->cur[s], &f->vel[s], &f->tgt[s], h / (float)sub, k, z);
        face_trans_t *tr = &f->trans[s];
        if (tr->active && !tr->swapped && f->t - tr->start >= (double)SC->close) {
            f->cur[s].shape = tr->to;
            tr->swapped = 1;
        }
        if (tr->active && f->t - tr->start >= (double)(SC->close + SC->open)) tr->active = 0;
    }

    f->va_phase = fmodf(f->va_phase + face_va_freq(f->va[1]) * h, FACE_TWO_PI_F);
    f->mic += (f->mic_target - f->mic) * smoothing(FACE_P.mic.smooth, h);
    f->jit[0] = face_rng_float(&f->rng);
    f->jit[1] = face_rng_float(&f->rng);
}

void face_tick(face_t *f, float dt)
{
    if (!(dt > 0)) return;
    if (dt > FACE_P.tick.max_dt) dt = FACE_P.tick.max_dt;
    int n = (int)ceilf(dt / FACE_P.tick.max_step);
    for (int i = 0; i < n; i++) substep(f, dt / (float)n);
}

static float closedness(const face_t *f, int s, float lid)
{
    const face_p_shape_change_t *SC = &FACE_P.shape_change;
    float c = face_max2(face_blink_closed((float)(f->t - f->blink_at), f->va[1]) * f->depth[s], lid);
    const face_trans_t *tr = &f->trans[s];
    if (tr->active) {
        float d = (float)(f->t - tr->start);
        c = face_max2(c, d < SC->close ? d / SC->close : 1 - (d - SC->close) / SC->open);
    }
    return face_clamp(c, 0, 1);
}

/* Eye in the frame: current shape + gaze, drift, motion, perspective, blink */
static void eye_render(const face_t *f, int s, const face_motion_out_t *m, float dx, float dy, float lid,
                       face_eye_frame_t *e)
{
    const face_p_eyes_t *E = &FACE_P.eyes;
    const float *p = f->cur[s].p;
    float side = s ? 1.0f : -1.0f;
    float lx = f->look[0] + dx, ly = f->look[1] + dy;
    float persp = 1 + side * lx * E->persp;
    float w = p[EW] * m->sx * persp, h = p[EH] * m->sy * persp;
    float c = closedness(f, s, lid);
    float hb = f->cur[s].shape == FACE_SHAPE_RECT ? face_max2(E->rect_min_h, h * (1 - c * E->squash)) : h * (1 - c);
    float k = h > 0 ? hb / h : 0;
    e->shape = f->cur[s].shape;
    e->side = (int8_t)side;
    e->x = p[EX] + lx + m->ox;
    e->y = p[EY] + ly * E->look_y + m->oy + (s ? -m->tilt : m->tilt);
    e->w = w;
    e->h = hb;
    e->r = face_min2(p[ER] * face_min2(1, k + E->r_keep), hb / 2);
    e->lt = p[ELT] * k;
    e->rt = p[ERT] * k;
    e->lb = p[ELB] * k;
}

void face_motion_of(const face_t *f, face_motion_out_t *m)
{
    face_motion_at(face_shown(f)->motion, f->t, (float)(f->t - f->layer_start), f->va[0], f->va[1], f->jit,
                   f->opts.motion_scale, f->va_phase, m);
}

void face_eyes_frame(const face_t *f, face_eye_frame_t out[2])
{
    const face_p_drift_t *DR = &FACE_P.drift;
    face_motion_out_t m;
    face_motion_of(f, &m);
    float dx = f->opts.drift ? DR->amp_x * face_perlin1(f->t * (double)DR->freq, (int32_t)DR->seed_x) : 0;
    float dy = f->opts.drift ? DR->amp_y * face_perlin1(f->t * (double)DR->freq, (int32_t)DR->seed_y) : 0;
    face_gaze_out_t gz;
    face_gaze_at(face_shown(f)->gaze, f->t, f->t - f->layer_start, &gz);
    eye_render(f, 0, &m, dx, dy, gz.lid[0], &out[0]);
    eye_render(f, 1, &m, dx, dy, gz.lid[1], &out[1]);
}

static void draw_eye(uint8_t *fb, const face_eye_frame_t *p, double t)
{
    const face_p_eyes_t *E = &FACE_P.eyes;
    const face_p_shapes_t *S = &FACE_P.shapes;
    float w = p->w, h = p->h;
    if (w < E->min_w || h < E->min_h) return;
    float x0 = p->x - w / 2, y0 = p->y - h / 2;
    switch (p->shape) {
    case FACE_SHAPE_RECT:
        face_fill_round_rect(fb, x0, y0, w, face_max2(E->rect_min_h, h), p->r, 1);
        if (p->lt > E->lid_min || p->rt > E->lid_min) {
            float pad = E->lid_pad;
            float lid[8] = { x0 - pad, y0 - pad, x0 + w + pad, y0 - pad, x0 + w + pad, y0 + p->rt, x0 - pad, y0 + p->lt };
            face_fill_poly(fb, lid, 4, 0);
        }
        if (p->lb > E->lb_min) {
            float K = h * E->lb_depth;
            face_fill_ellipse(fb, p->x, y0 + h + K - p->lb, w * E->lb_width, K, 0);
        }
        break;
    case FACE_SHAPE_ARC: {
        const face_p_shapes_arc_t *A = &S->arc;
        float rx = w / 2 - A->inset, ry = face_max2(A->ry_min, h / 2), cy = p->y + ry * A->cy;
        int n = (int)A->dots;
        for (int i = 0; i <= n; i++) {
            float a = FACE_PI_F + FACE_PI_F * (float)i / A->dots;
            face_dot(fb, p->x + rx * cosf(a), cy + ry * sinf(a), A->dot_r, 1);
        }
        break;
    }
    case FACE_SHAPE_LINE: {
        float T = S->line.thick;
        face_fill_round_rect(fb, x0, p->y - T / 2, w, T, T / 2, 1);
        break;
    }
    case FACE_SHAPE_HEART:
        face_heart(fb, p->x, p->y, face_min2(w / S->heart.size_w, h / 2), 1);
        break;
    case FACE_SHAPE_X: {
        float a = face_min2(w, h) / 2 - S->x.inset;
        face_thick_line(fb, p->x - a, p->y - a, p->x + a, p->y + a, S->x.r, 1);
        face_thick_line(fb, p->x - a, p->y + a, p->x + a, p->y - a, S->x.r, 1);
        break;
    }
    case FACE_SHAPE_SPIRAL: {
        const face_p_shapes_spiral_t *Sp = &S->spiral;
        float R = face_min2(w, h) / 2 - Sp->inset;
        /* The eyes spin toward each other; the angle is reduced modulo in double */
        float rot = (p->side < 0 ? 1.0f : -1.0f) * face_ang(t, Sp->spin, 0);
        int n = (int)Sp->dots;
        for (int i = 0; i <= n; i++) {
            float k = (float)i / Sp->dots, a = k * FACE_TWO_PI_F * Sp->turns + rot;
            face_dot(fb, p->x + cosf(a) * R * k, p->y + sinf(a) * R * k, Sp->dot_r, 1);
        }
        break;
    }
    case FACE_SHAPE_CHEVRON: {
        /* Scrunched eyes > <: two thick strokes meeting at a point on the nose side */
        const face_p_shapes_chevron_t *C = &S->chevron;
        float a = w / 2 - C->inset, b = face_min2(h / 2, a * C->open);
        float tip = p->x - (float)p->side * a, back = p->x + (float)p->side * a;
        face_thick_line(fb, back, p->y - b, tip, p->y, C->r, 1);
        face_thick_line(fb, back, p->y + b, tip, p->y, C->r, 1);
        break;
    }
    default:
        break;
    }
}

/* The drawing sequence, into the supersampled grid the primitives now target. fb is vestigial
 * (the primitives ignore it); it is kept so draw_eye/overlays/mouth signatures stay untouched. */
static void render_seq(const face_t *f, uint8_t *fb)
{
    face_eye_frame_t e[2];
    face_eyes_frame(f, e);
    draw_eye(fb, &e[0], f->t);
    draw_eye(fb, &e[1], f->t);
    const face_layer_t *lay = face_shown(f);
    face_draw_overlays(fb, lay->overlays, &e[0], &e[1], f->t, (float)(f->t - f->layer_start), f->mic);
    if ((lay->overlays & FACE_OV_MOUTH) || (f->state == FACE_STATE_SPEAKING && f->opts.mouth))
        face_draw_mouth(fb, f->speech);
}

void face_render(const face_t *f, uint8_t fb[FACE_FB_SIZE])
{
    memset(fb, 0, FACE_FB_SIZE);
    if (!face_hi_begin()) return;   /* no grid (PSRAM shortage): leave the frame blank */
    render_seq(f, fb);
    face_hi_to_fb(fb);
}

int face_render_cov(const face_t *f, uint8_t cov[FACE_W * FACE_H])
{
    if (!face_hi_begin()) return 0;
    render_seq(f, NULL);
    face_hi_to_cov(cov);
    return 1;
}

static bool find_name(const char *const *names, int n, const char *name, int *out)
{
    if (!name) return false;
    for (int i = 0; i < n; i++) {
        if (strcmp(names[i], name) == 0) {
            *out = i;
            return true;
        }
    }
    return false;
}

bool face_emotion_from_name(const char *name, face_emotion_t *out)
{
    int i;
    if (!find_name(FACE_EMOTION_NAMES, FACE_EMO_COUNT, name, &i)) return false;
    if (out) *out = (face_emotion_t)i;
    return true;
}

bool face_state_from_name(const char *name, face_state_t *out)
{
    int i;
    if (!find_name(FACE_STATE_NAMES, FACE_STATE_COUNT, name, &i)) return false;
    if (out) *out = (face_state_t)i;
    return true;
}

bool face_activity_from_name(const char *name, face_activity_t *out)
{
    int i;
    if (!find_name(FACE_ACTIVITY_NAMES, FACE_ACT_COUNT, name, &i)) return false;
    if (out) *out = (face_activity_t)i;
    return true;
}

const char *face_activity_name(face_activity_t a)
{
    return (unsigned)a < FACE_ACT_COUNT ? FACE_ACTIVITY_NAMES[a] : NULL;
}

const char *face_emotion_name(face_emotion_t e)
{
    return (unsigned)e < FACE_EMO_COUNT ? FACE_EMOTION_NAMES[e] : NULL;
}

const char *face_state_name(face_state_t s)
{
    return (unsigned)s < FACE_STATE_COUNT ? FACE_STATE_NAMES[s] : NULL;
}
