/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Face model: the V-A plane, eye targets, blinking, motion. Mirrors js/model.js
 * line by line; constants come from FACE_P (presets/face.json). */
#include "face_model.h"
#include "face_noise.h"

/* Bilinear blend of four corner faces: P0 + V*E_V + A*E_A + V*A*E_VA, where P0 is
 * the mean of the corners, so the formula passes exactly through the corners */
static float bilinear(float pp, float pm, float mp, float mm, float v, float a)
{
    float p0 = (pp + pm + mp + mm) / 4, ev = (pp + pm - mp - mm) / 4;
    float ea = (pp + mp - pm - mm) / 4, eva = (pp - pm - mp + mm) / 4;
    return p0 + v * ev + a * ea + v * a * eva;
}

#define CORNERS(k) FACE_P.corners.pp.k, FACE_P.corners.pm.k, FACE_P.corners.mp.k, FACE_P.corners.mm.k

/* Features of one quadrant: rectified links max(0, ...): absent in the neutral face */
void face_va_face(float v, float a, float F[FACE_K_COUNT])
{
    const face_p_couplings_t *K = &FACE_P.couplings;
    F[FACE_K_W] = bilinear(CORNERS(w), v, a);
    F[FACE_K_H] = bilinear(CORNERS(h), v, a);
    F[FACE_K_R] = bilinear(CORNERS(r), v, a);
    F[FACE_K_Y] = bilinear(CORNERS(y), v, a);
    F[FACE_K_LID_IN] = K->anger * face_pos(-v) * powf(face_pos(a), K->anger_pow);
    F[FACE_K_LID_OUT] = K->sad * face_pos(-v) * (K->sad_base - K->sad_a * a);
    F[FACE_K_LID_SLEEP] = K->sleepy * powf(face_pos(-a), K->sleepy_pow);
    F[FACE_K_LB] = K->duchenne * face_pos(v) * face_pos(v) * (K->duchenne_base + K->duchenne_a * a);
}

/* Eye target: a V-A point plus an emotion feature. An eye's own feature replaces the shared one
 * by key rather than adding to it. def = NULL means a custom point */
void face_eye_target(const face_def_t *def, float v, float a, int side, face_eye_t *out)
{
    static const face_sig_t none;
    const face_p_eyes_t *E = &FACE_P.eyes;
    const face_sig_t *base = def ? &def->sig : &none;
    const face_sig_t *own = def ? (side < 0 ? &def->sig_l : &def->sig_r) : &none;
    float F[FACE_K_COUNT], g[FACE_K_COUNT];
    face_va_face(v, a, F);
    for (int k = 0; k < FACE_K_COUNT; k++) {
        unsigned bit = 1u << k;
        if (own->set_mask & bit) g[k] = own->set[k];
        else if (base->set_mask & bit) g[k] = base->set[k];
        else g[k] = F[k] + ((own->add_mask & bit) ? own->add[k] : (base->add_mask & bit) ? base->add[k] : 0.0f);
    }
    float look_x = own->has_look_x ? own->look_x : base->has_look_x ? base->look_x : 0.0f;
    float look_y = own->has_look_y ? own->look_y : base->has_look_y ? base->look_y : 0.0f;
    float sl = g[FACE_K_LID_SLEEP], h = g[FACE_K_H];
    out->shape = own->has_shape ? own->shape : base->has_shape ? base->shape : FACE_SHAPE_RECT;
    out->p[EX] = E->cx + (float)side * E->dx + look_x;
    out->p[EY] = g[FACE_K_Y] + look_y;
    out->p[EW] = g[FACE_K_W];
    out->p[EH] = h;
    out->p[ER] = g[FACE_K_R];
    out->p[ELT] = (side < 0 ? g[FACE_K_LID_OUT] : g[FACE_K_LID_IN]) + sl;
    out->p[ERT] = (side < 0 ? g[FACE_K_LID_IN] : g[FACE_K_LID_OUT]) + sl;
    out->p[ELB] = face_min2(g[FACE_K_LB], h * E->lb_max);
}

/* Blink B(t): sin^alpha when closing, cos^beta when opening; slower when drowsy.
 * b < 0, NaN and "never blinked" (inf) mean the eye is open */
float face_blink_closed(float b, float a)
{
    const face_p_blink_t *B = &FACE_P.blink;
    float slow = 1 + B->sleepy_slow * face_pos(-a);
    float tc = B->close * slow, th = B->hold * slow, to = B->open * slow;
    if (!(b >= 0)) return 0;
    if (b < tc) return powf(sinf(FACE_PI_F * b / (2 * tc)), B->alpha);
    if (b < tc + th) return 1;
    if (b < tc + th + to) return powf(cosf(FACE_PI_F * (b - tc - th) / (2 * to)), B->beta);
    return 0;
}

/* V-A breathing frequency: grows with arousal. The phase accumulates in steps (phi += f*h),
 * rather than being taken as t*f: otherwise every change of A would make the phase jump by t*df, and after
 * a week of uptime the breathing would turn into noise */
float face_va_freq(float a)
{
    return FACE_P.motions.va.freq + FACE_P.motions.va.freq_a * a;
}

/* Motion of the whole face. t is absolute time, d is time since the layer start, jit is two random
 * numbers of the step, scale is the overall amplitude, va_phase is the accumulated V-A breathing phase */
void face_motion_at(int motion, double t, float d, float v, float a, const float jit[2], float scale,
                    float va_phase, face_motion_out_t *o)
{
    const face_p_motions_t *M = &FACE_P.motions;
    o->ox = 0; o->oy = 0; o->sx = 1; o->sy = 1; o->tilt = 0;
    switch (motion) {
    case FACE_MOTION_VA: {
        const face_p_motions_va_t *m = &M->va;
        float s = sinf(va_phase);
        o->oy = s * (m->amp + m->amp_sleepy * face_pos(-a));
        o->sy = 1 + s * m->sy;
        if (a > m->a_min && v > m->v_min) {
            float k = (a - m->a_min) / (1 - m->a_min) * (v - m->v_min) / (1 - m->v_min);
            o->oy -= fabsf(face_osc(t, m->hop_freq, 0)) * m->hop * k;
        }
        if (a > m->a_min && v < -m->v_min) {
            float k = (a - m->a_min) / (1 - m->a_min) * (-v - m->v_min) / (1 - m->v_min);
            o->ox += (jit[0] - 0.5f) * m->jitter * k;
        }
        break;
    }
    case FACE_MOTION_BREATHE: {
        float s = face_osc(t, M->breathe.freq, 0);
        o->oy = s * M->breathe.amp; o->sy = 1 + s * M->breathe.sy;
        break;
    }
    case FACE_MOTION_BREATHE_SLOW: {
        float s = face_osc(t, M->breathe_slow.freq, 0);
        o->oy = s * M->breathe_slow.amp; o->sx = 1 + s * M->breathe_slow.sx;
        break;
    }
    case FACE_MOTION_BOUNCE: {
        const face_p_motions_bounce_t *m = &M->bounce;
        float p = fabsf(face_osc(t, m->freq, 0)), g = powf(1 - p, m->squash_pow);
        o->oy = -p * m->amp; o->sy = 1 - g * m->sy; o->sx = 1 + g * m->sx;
        break;
    }
    case FACE_MOTION_GIGGLE: {
        float s = face_osc(t, M->giggle.freq, 0);
        o->oy = s * M->giggle.amp; o->sy = 1 + s * M->giggle.sy;
        break;
    }
    case FACE_MOTION_DROOP: {
        float s = face_osc(t, M->droop.freq, 0);
        o->oy = M->droop.offset + s * M->droop.amp; o->sy = 1 + s * M->droop.sy;
        break;
    }
    case FACE_MOTION_HOP: {
        const face_p_motions_hop_t *m = &M->hop;
        if (d < m->up) {
            float s = sinf(d / m->up * FACE_PI_F);
            o->oy = -s * m->height; o->sy = 1 + s * m->up_sy; o->sx = 1 - s * m->up_sx;
        } else if (d < m->up + m->land) {
            float s = sinf((d - m->up) / m->land * FACE_PI_F);
            o->sy = 1 - s * m->land_sy; o->sx = 1 + s * m->land_sx;
        } else {
            o->oy = face_osc(t, m->rest_freq, 0) * m->rest_amp;
        }
        break;
    }
    case FACE_MOTION_SWAY: {
        float s = face_osc(t, M->sway.freq, 0);
        o->ox = s * M->sway.amp; o->tilt = s * M->sway.tilt;
        break;
    }
    case FACE_MOTION_SHY:
        o->ox = face_osc(t, M->shy.freq, 0) * M->shy.amp;
        o->oy = M->shy.offset + face_osc(t, M->shy.bob_freq, 0) * M->shy.bob;
        break;
    case FACE_MOTION_TREMBLE:
        o->ox = (jit[0] - 0.5f) * M->tremble.x;
        o->oy = (jit[1] - 0.5f) * M->tremble.y;
        break;
    case FACE_MOTION_PULSE: {
        float s = powf(face_pos(face_osc(t, M->pulse.freq, 0)), M->pulse.pow);
        o->sx = o->sy = 1 + s * M->pulse.scale;
        break;
    }
    case FACE_MOTION_WOBBLE:
        o->ox = face_osc(t, M->wobble.freq, 0) * M->wobble.amp;
        o->tilt = face_osc(t, M->wobble.freq, (double)M->wobble.tilt_phase) * M->wobble.tilt;
        break;
    case FACE_MOTION_LEAN:
        o->oy = M->lean.oy;
        o->sx = o->sy = M->lean.scale + face_osc(t, M->lean.freq, 0) * M->lean.amp;
        break;
    case FACE_MOTION_SIGH: {
        /* Sigh: slow rise (inhale), fast drop with a squat (exhale), pause */
        const face_p_motions_sigh_t *m = &M->sigh;
        float ph = face_frac1(t, m->freq, 0);
        if (ph < m->rise) {
            float s = sinf(FACE_PI_F / 2 * ph / m->rise);
            o->oy = -s * m->up;
            o->sy = 1 + s * m->sy;
        } else if (ph < m->rise + m->fall) {
            float q = (ph - m->rise) / m->fall;
            o->oy = -(1 - q) * m->up;
            o->sy = 1 + (1 - q) * m->sy - sinf(FACE_PI_F * q) * m->drop;
        }
        break;
    }
    case FACE_MOTION_DOZE: {
        /* Sleep: drowsy breathing and slow drift of the whole face, against OLED burn-in */
        const face_p_motions_doze_t *m = &M->doze;
        float s = face_osc(t, m->freq, 0);
        o->ox = face_osc(t, m->wfx, 0) * m->wx;
        o->oy = s * m->amp + face_osc(t, m->wfy, (double)m->wph) * m->wy;
        o->sx = 1 + s * m->sx;
        break;
    }
    case FACE_MOTION_JAB: {
        /* Flipping off: a sharp lunge toward the viewer, then the chin stays up */
        const face_p_motions_jab_t *m = &M->jab;
        if (d < m->dur) {
            float s = sinf(FACE_PI_F * d / m->dur);
            o->sx = o->sy = 1 + s * m->lunge;
            o->oy = -s * m->up;
        } else {
            /* The rest pose eases in, so the face does not jump when the lunge ends */
            o->oy = face_smooth01((d - m->dur) / m->settle) * (m->rest_oy + face_osc(t, m->rest_freq, 0) * m->rest_amp);
        }
        break;
    }
    case FACE_MOTION_RANT: {
        /* Swearing: shouted syllables bounce the face, and it shakes */
        const face_p_motions_rant_t *m = &M->rant;
        float s = fabsf(face_osc(t, m->freq, 0));
        o->oy = -s * m->amp;
        o->sy = 1 + s * m->sy;
        o->ox = (jit[0] - 0.5f) * m->shake;
        break;
    }
    case FACE_MOTION_COWER: {
        /* Fear, the submissive twin of anger: the face shrinks and sinks, then shivers */
        const face_p_motions_cower_t *m = &M->cower;
        float k = face_smooth01(d / m->in);
        o->sx = o->sy = 1 - k * (1 - m->scale);
        o->oy = k * m->oy + (jit[1] - 0.5f) * m->y;
        o->ox = (jit[0] - 0.5f) * m->x;
        break;
    }
    case FACE_MOTION_RECOIL: {
        /* Disgust: a shudder, the face pulls back and away, then a slow queasy sway */
        const face_p_motions_recoil_t *m = &M->recoil;
        float k = face_smooth01(d / m->in);
        o->ox = k * m->dx + face_osc(t, m->sway_freq, 0) * m->sway;
        if (d < m->shudder) o->ox += sinf(d * m->shudder_freq) * m->shudder_amp * (1 - d / m->shudder);
        o->sx = o->sy = 1 - k * m->shrink;
        o->tilt = k * m->tilt;
        break;
    }
    case FACE_MOTION_TILT:
        /* Tender: the head tilts and slowly sways, listening with sympathy */
        o->tilt = M->tilt.tilt + face_osc(t, M->tilt.freq, 0) * M->tilt.amp;
        o->oy = face_osc(t, M->tilt.bob_freq, 0) * M->tilt.bob;
        break;
    case FACE_MOTION_NOD: {
        /* Aye-aye: `count` quick nods, then calm breathing */
        const face_p_motions_nod_t *m = &M->nod;
        if (d < m->dur) {
            float p = fabsf(sinf(FACE_PI_F * m->count * d / m->dur));
            o->oy = p * m->depth;
            o->sy = 1 - p * m->sy;
        } else {
            o->oy = face_smooth01((d - m->dur) / m->settle) * face_osc(t, m->rest_freq, 0) * m->rest_amp;
        }
        break;
    }
    default: /* NONE */
        break;
    }
    o->ox *= scale; o->oy *= scale; o->tilt *= scale;
    o->sx = 1 + (o->sx - 1) * scale;
    o->sy = 1 + (o->sy - 1) * scale;
}

double face_event_at(double t, float period, float p, float seed)
{
    double k = floor(t / (double)period);
    return (float)face_hash_u16((int32_t)k, (int32_t)seed) < p * 65536.0f ? t - k * (double)period : -1.0;
}

float face_smooth01(float x)
{
    float u = face_clamp(x, 0, 1);
    return u * u * (3 - 2 * u);
}

float face_edge_in(double u, float dur, float edge)
{
    double left = (double)dur - u;
    return face_smooth01((float)((u < left ? u : left) / (double)edge));
}

float face_sip_level(double t)
{
    const face_p_overlays_cup_t *C = &FACE_P.overlays.cup;
    double u = face_event_at(t, C->sip_period, C->sip_p, C->sip_seed);
    return u >= 0 && u < (double)C->sip_dur ? face_edge_in(u, C->sip_dur, C->sip_edge) : 0;
}

/* Gaze: mirrors gazeAt from js/model.js. Everything computed from absolute t
 * (period remainder, event time) is double, as in JS */
void face_gaze_at(int gaze, double t, double d, face_gaze_out_t *g)
{
    const face_p_gazes_t *G = &FACE_P.gazes;
    g->own = false;
    g->x = g->y = 0;
    g->lid[0] = g->lid[1] = 0;
    switch (gaze) {
    case FACE_GAZE_STILL:
        g->own = true;
        break;
    case FACE_GAZE_TWITCH: {
        /* Right eyelid twitch: 2-3 quick squints at rare moments */
        const face_p_gazes_twitch_t *T = &G->twitch;
        double u = face_event_at(t, T->period, T->p, T->seed);
        if (u >= 0 && u < (double)T->dur) g->lid[1] = T->depth * fabsf(sinf((float)(FACE_PI_D * (double)T->freq * u)));
        break;
    }
    case FACE_GAZE_ROLL: {
        /* Roll the eyes in an arc over the top: at once and sometimes later; otherwise "haughty" */
        const face_p_gazes_roll_t *R = &G->roll;
        g->own = true;
        g->y = R->rest_y;
        double u = d < (double)R->dur ? d : face_event_at(t, R->period, R->p, R->seed);
        if (u >= 0 && u < (double)R->dur) {
            float th = (float)(FACE_PI_D * (1.0 - u / (double)R->dur));
            g->x = R->rx * cosf(th);
            g->y = -R->ry * sinf(th);
        }
        break;
    }
    case FACE_GAZE_ASIDE: {
        /* Look aside; at the end of the period it lazily moves to a random side */
        const face_p_gazes_aside_t *A = &G->aside;
        double q = t / (double)A->period, k = floor(q);
        float u = (float)(q - k);
        float a = face_hash_u16((int32_t)k, (int32_t)A->seed) < 32768u ? -1.0f : 1.0f;
        float b = face_hash_u16((int32_t)k + 1, (int32_t)A->seed) < 32768u ? -1.0f : 1.0f;
        g->own = true;
        g->x = A->x * (a + (b - a) * face_smooth01((u - (1 - A->trans)) / A->trans));
        g->y = A->y;
        break;
    }
    case FACE_GAZE_READ: {
        /* A line left to right, return by a spring saccade; after the page, a page turn */
        const face_p_gazes_read_t *Rd = &G->read;
        const face_p_overlays_book_t *B = &FACE_P.overlays.book;
        double n = (double)B->lines * (double)B->line, u = fmod(t, n + (double)B->flip);
        g->own = true;
        if (u < n) {
            double i = floor(u / (double)B->line);
            g->x = Rd->x0 + (Rd->x1 - Rd->x0) * (float)((u - i * (double)B->line) / (double)B->line);
            g->y = Rd->y0 + (float)i * Rd->dy;
        } else {
            g->x = Rd->x1 + (Rd->x0 - Rd->x1) * (float)((u - n) / (double)B->flip);
            g->y = Rd->flip_y;
        }
        break;
    }
    case FACE_GAZE_WRITE: {
        /* Eyes follow the pencil */
        const face_p_overlays_pencil_t *N = &FACE_P.overlays.pencil;
        double u = fmod(t, (double)N->line + (double)N->pause);
        float s = (float)(u / (double)N->line);
        if (s > 1) s = 1;
        g->own = true;
        g->x = (N->x0 + (N->x1 - N->x0) * s - (float)FACE_W / 2) * G->write.k;
        g->y = G->write.y;
        break;
    }
    case FACE_GAZE_POTTY: {
        /* Straining: squint and rare strong squints; sometimes peeks out from behind the newspaper */
        const face_p_gazes_potty_t *Pt = &G->potty;
        double pk = face_event_at(t, Pt->peek_period, Pt->peek_p, Pt->peek_seed);
        float e = pk >= 0 && pk < (double)Pt->peek_dur ? face_edge_in(pk, Pt->peek_dur, Pt->peek_edge) : 0;
        double pu = face_event_at(t, Pt->push_period, Pt->push_p, Pt->push_seed);
        float push = pu >= 0 && pu < (double)Pt->push_dur ? sinf((float)(FACE_PI_D * pu / (double)Pt->push_dur)) : 0;
        float lid = (Pt->squint + (Pt->push - Pt->squint) * push) * (1 - e);
        g->own = true;
        g->x = face_osc(t, Pt->freq, 0) * Pt->x * (1 - e) +
               (e > 0 ? sinf((float)((double)Pt->peek_freq * pk)) * Pt->peek_x * e : 0);
        g->y = Pt->y + (Pt->peek_y - Pt->y) * e;
        g->lid[0] = g->lid[1] = lid;
        break;
    }
    case FACE_GAZE_TEA: {
        /* Looking into the cup; on a sip the eyes close with pleasure */
        const face_p_gazes_tea_t *Te = &G->tea;
        float s = face_sip_level(t);
        g->own = true;
        g->x = face_osc(t, Te->freq, 0) * Te->x;
        g->y = Te->y + (Te->sip_y - Te->y) * s;
        g->lid[0] = g->lid[1] = Te->lid * s;
        break;
    }
    case FACE_GAZE_DREAM: {
        /* Gaze up, at the cloud, slowly wandering; lids slightly lowered */
        const face_p_gazes_dream_t *Dr = &G->dream;
        g->own = true;
        g->x = Dr->x + Dr->wander * face_perlin1(t * (double)Dr->freq, (int32_t)Dr->seed_x);
        g->y = Dr->y + Dr->wander * face_perlin1(t * (double)Dr->freq, (int32_t)Dr->seed_y);
        g->lid[0] = g->lid[1] = Dr->lid;
        break;
    }
    case FACE_GAZE_DART: {
        /* Fear: the gaze darts between the sides and the viewer, looking for a way out */
        const face_p_gazes_dart_t *Da = &G->dart;
        double k = floor(t / (double)Da->period);
        int side = (int)(face_hash_u16((int32_t)k, (int32_t)Da->seed) % 3u) - 1;
        g->own = true;
        g->x = Da->x * (float)side;
        g->y = Da->y;
        break;
    }
    case FACE_GAZE_AVERT: {
        /* Disgust: looks away and down with squeezed eyes; now and then a quick glance back at it */
        const face_p_gazes_avert_t *Av = &G->avert;
        double u = face_event_at(t, Av->period, Av->p, Av->seed);
        float back = u >= 0 && u < (double)Av->dur ? sinf((float)(FACE_PI_D * u / (double)Av->dur)) : 0;
        g->own = true;
        g->x = Av->x * (1 - back);
        g->y = Av->y * (1 - back);
        g->lid[0] = Av->lid_l;
        g->lid[1] = Av->lid_r;
        break;
    }
    default: /* NONE */
        break;
    }
}
