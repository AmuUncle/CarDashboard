/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Overlays over the eyes, and the mouth: mirrors js/overlays.js. Activity props (book, newspaper,
 * cup, cloud) cover the eyes - they clear pixels, so they are drawn first. Glossy eyes and then
 * sunglasses clear pixels too and come next: sunglasses last, so they hide the eyes whatever they
 * look like. The other overlays only light pixels, and their drawing order does not matter. Everything computed from absolute t (period remainder, event time) is
 * double, as in JS. */
#include "face_draw.h"
#include "face_model.h"

#define NELEM(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const face_sprite_t *spr(int i) { return &FACE_SPRITES[i]; }

/* Frame: a rectangle with a cleared middle - a sheet of paper, a page */
static void frame(uint8_t *fb, float x, float y, float w, float h)
{
    face_fill_round_rect(fb, x, y, w, h, 0, 1);
    face_fill_round_rect(fb, x + 1, y + 1, w - 2, h - 2, 0, 0);
}

/* A line of "text": a stroke with a 2-dot gap every word; k shifts the words */
static void text_line(uint8_t *fb, float y, float x0, float x1, int word, int k)
{
    for (int x = (int)face_rnd(x0); (float)x <= x1; x++)
        if ((x + 5 * k) % word >= 2) face_px(fb, (float)x, y, 1);
}

static void book_page(uint8_t *fb, float x, int k)
{
    const face_p_overlays_book_t *B = &FACE_P.overlays.book;
    frame(fb, x, B->y, B->w, B->h);
    for (int j = 0; j < (int)B->lines; j++)
        text_line(fb, B->y + B->line_y + (float)j * B->line_gap, x + B->pad, x + B->w - 1 - B->pad, (int)B->word, j + 3 * k);
}

static void draw_props(uint8_t *fb, uint32_t mask, double t)
{
    const face_p_overlays_t *O = &FACE_P.overlays;
    if (mask & FACE_OV_NEWSPAPER) {
        const face_p_overlays_newspaper_t *N = &O->newspaper;
        float x = N->x, y = N->y, mid = x + N->w / 2;
        frame(fb, x, y, N->w, N->h);
        face_fill_round_rect(fb, x + N->pad, y + N->head_y, N->head_w, N->head_h, 0, 1);
        for (int j = 0; j < NELEM(N->rows); j++) {
            text_line(fb, y + N->rows[j], x + N->pad, mid - N->col_gap / 2, (int)N->word, j);
            text_line(fb, y + N->rows[j], mid + N->col_gap / 2, x + N->w - 1 - N->pad, (int)N->word, j + 4);
        }
        /* Rustle: the top right corner folds for a moment - only the top page of the newspaper changes */
        double ru = face_event_at(t, N->rustle_period, N->rustle_p, N->rustle_seed);
        if (ru >= 0 && ru < (double)N->rustle_dur) {
            float xr = x + N->w - 1;
            int k = (int)N->fold;
            for (int i = 0; i < k; i++) face_hspan(fb, y + (float)i, xr - (float)k + (float)i + 1, xr, 0);
            for (int i = 0; i <= k; i++) {
                face_px(fb, xr - (float)k + (float)i, y + (float)i, 1);
                face_px(fb, xr - (float)k, y + (float)i, 1);
                face_px(fb, xr - (float)k + (float)i, y + (float)k, 1);
            }
        }
    }
    if (mask & FACE_OV_BOOK) {
        /* Two pages with a shared spine; after the lines of a page, a page turn */
        const face_p_overlays_book_t *B = &O->book;
        double n = (double)B->lines * (double)B->line, u = fmod(t, n + (double)B->flip);
        book_page(fb, B->cx - B->w + 1, 0);
        book_page(fb, B->cx, 1);
        if (u >= n) {
            double s = (u - n) / (double)B->flip;
            float ww = (float)floor((double)B->w * fabs(1 - 2 * s) + 0.5);
            if (ww >= 2) frame(fb, s < 0.5 ? B->cx : B->cx - ww + 1, B->y - 1, ww, B->h + 1);
        }
    }
    if (mask & FACE_OV_CUP) {
        /* A cup with a handle on a saucer; it rises on a sip */
        const face_p_overlays_cup_t *C = &O->cup;
        float s = face_sip_level(t), x = C->cx - C->w / 2, y = C->y - C->rise * s;
        float hx = x + C->w + C->handle_r - 1, hy = y + C->handle_dy;
        face_fill_round_rect(fb, x - 1, y - 1, C->w + 2 * C->handle_r + 2, C->h + 2, 0, 0);
        face_fill_ellipse(fb, hx, hy, C->handle_r, C->handle_r, 1);
        face_fill_ellipse(fb, hx, hy, C->handle_hole, C->handle_hole, 0);
        face_fill_round_rect(fb, x, y, C->w, C->h, C->r, 1);
        face_fill_round_rect(fb, x + 1, y + 1, C->w - 2, C->h - 2, C->r - 1, 0);
        face_hspan(fb, C->y + C->h + 1, C->cx - C->saucer_w / 2, C->cx + C->saucer_w / 2 - 1, 1);
    }
    if (mask & FACE_OV_CLOUD) {
        /* Thought cloud: circles, the middle cleared - a common outline remains; the picture inside changes */
        const face_p_overlays_cloud_t *Cl = &O->cloud;
        static const int icons[3] = { FACE_SPR_HEART, FACE_SPR_SPARK_L, FACE_SPR_NOTE };
        float by = face_osc(t, Cl->bob_freq, 0) * Cl->bob;
        for (int i = 0; i < NELEM(Cl->puffs); i++)
            face_dot(fb, Cl->cx + Cl->puffs[i][0], Cl->cy + by + Cl->puffs[i][1], Cl->puffs[i][2], 1);
        for (int i = 0; i < NELEM(Cl->puffs); i++)
            face_dot(fb, Cl->cx + Cl->puffs[i][0], Cl->cy + by + Cl->puffs[i][1], Cl->puffs[i][2] - Cl->line, 0);
        for (int i = 0; i < NELEM(Cl->bubbles); i++)
            face_dot(fb, Cl->bubbles[i][0], Cl->bubbles[i][1], Cl->bubbles[i][2], 1);
        face_sprite_c(fb, spr(icons[face_step_of(t, Cl->icon_freq, 3)]), Cl->cx, Cl->cy + by + Cl->icon_dy, 1, 1);
    }
    if (mask & FACE_OV_PENCIL) {
        /* A pencil draws a wavy line with gaps; at the end of the line it rises */
        const face_p_overlays_pencil_t *N = &O->pencil;
        const face_sprite_t *P = spr(FACE_SPR_PENCIL);
        double u = fmod(t, (double)N->line + (double)N->pause), s = u / (double)N->line;
        if (s > 1) s = 1;
        double xe = (double)N->x0 + (double)(N->x1 - N->x0) * s;
        int word = (int)N->word;
        for (int i = 0; (double)N->x0 + i <= xe; i++) {
            float x = N->x0 + (float)i;
            if (i % word != word - 1) face_px(fb, x, N->y + N->wave * sinf(x * N->wave_k), 1);
        }
        float lift = s < 1 ? N->scribble * fabsf(face_osc(t, N->scribble_freq, 0)) : N->lift;
        float xf = (float)xe;
        face_sprite(fb, P, xf, N->y + N->wave * sinf(xf * N->wave_k) - (float)P->h + 1 - lift, 1, 1, 1);
    }
}

/* A 45-degree glint stroke x + y = c inside the rectangle [x0, x1] x [y0, y1] of a lens */
static void glint(uint8_t *fb, float x0, float y0, float x1, float y1, float c, float r, int v)
{
    float xa = face_max2(x0, c - y1), xb = face_min2(x1, c - y0);
    if (xa < xb) face_thick_line(fb, xa, c - xa, xb, c - xb, r, v);
}

/* Dark sunglasses: they drop onto the eyes from above when the layer starts. A white rim with
 * cleared, tinted glass (the eyes hide behind it), a flat top, one thick bar over both lenses,
 * a bright reflection in the upper corner and, now and then, a bright glint sweeping across */
static void shades(uint8_t *fb, const face_eye_frame_t *L, const face_eye_frame_t *R, double t, float d)
{
    const face_p_overlays_shades_t *S = &FACE_P.overlays.shades;
    float dy = -(1 - face_smooth01(d / S->in)) * S->drop, m = S->rim;
    double u = fmod(t, (double)S->glint_period);
    const face_eye_frame_t *eyes[2] = { L, R };
    for (int e = 0; e < 2; e++) {
        const face_eye_frame_t *E = eyes[e];
        float x0 = E->x - S->w / 2, y0 = E->y + dy - S->h / 2;
        face_fill_round_rect(fb, x0, y0, S->w, S->h, S->r, 1);
        face_fill_round_rect(fb, x0, y0, S->w, S->h / 2, 0, 1);
        face_fill_round_rect(fb, x0 + m, y0 + m, S->w - 2 * m, S->h - 2 * m, S->r - m, 0);
        face_fill_round_rect(fb, x0 + m, y0 + m, S->w - 2 * m, S->h / 2 - m, 0, 0);
        float gx0 = x0 + m + 1, gy0 = y0 + S->bar, gx1 = x0 + S->w - m - 2, gy1 = y0 + S->h - m - 2;
        /* Tint: a line across the glass every `tint` rows. The row count comes from preset integers,
         * not from comparing gy0 + i with gy1: the last row sits exactly on that boundary, where
         * float in C and double in JS could decide differently */
        int tint = (int)S->tint, rows = (int)(S->h - m - 2 - S->bar);
        for (int i = 1; i <= rows; i += tint) face_hspan(fb, gy0 + (float)i, gx0, gx1, 1);
        for (int k = 0; k < NELEM(S->glare); k++) glint(fb, gx0, gy0, gx1, gy1, gx0 + gy0 + S->glare[k], S->glare_r, 1);
        if (u < (double)S->glint_dur)
            glint(fb, gx0, gy0, gx1, gy1, gx0 + gy0 + (float)((double)(gx1 - gx0 + gy1 - gy0) * u / (double)S->glint_dur),
                  S->glint_r, 1);
    }
    float b = S->bar / 2, yl = L->y + dy - S->h / 2 + b - 0.5f, yr = R->y + dy - S->h / 2 + b - 0.5f;
    face_thick_line(fb, L->x - S->w / 2 + b, yl, R->x + S->w / 2 - b, yr, b, 1);
}

/* Big glossy eyes: the eye becomes a white rim around a dark pupil with two catchlights that
 * quiver a little. A closing eye (blink) stays plain white */
static void shine(uint8_t *fb, const face_eye_frame_t *E, double t)
{
    const face_p_overlays_shine_t *S = &FACE_P.overlays.shine;
    float m = S->rim;
    if (E->h < S->min_h) return;
    face_fill_round_rect(fb, E->x - E->w / 2 + m, E->y - E->h / 2 + m, E->w - 2 * m, E->h - 2 * m, E->r - m, 0);
    float q = face_osc(t, S->freq, 0) * S->quiver;
    face_dot(fb, E->x + S->big[0] * E->w + q, E->y + S->big[1] * E->h, S->big[2], 1);
    face_dot(fb, E->x + S->small[0] * E->w - q, E->y + S->small[1] * E->h, S->small[2], 1);
}

void face_draw_overlays(uint8_t *fb, uint32_t mask, const face_eye_frame_t *L, const face_eye_frame_t *R,
                        double t, float d, float mic)
{
    const face_p_overlays_t *O = &FACE_P.overlays;
    draw_props(fb, mask, t);
    if (mask & FACE_OV_SHINE) {
        shine(fb, L, t);
        shine(fb, R, t);
    }
    if (mask & FACE_OV_SHADES) shades(fb, L, R, t, d);
    if (mask & FACE_OV_STEAM) {
        /* Steam over the cup; on a sip the cup is at the mouth, no steam */
        const face_p_overlays_steam_t *S = &O->steam;
        const face_p_overlays_cup_t *C = &O->cup;
        if (!(face_sip_level(t) > 0)) {
            int n = (int)S->count;
            for (int i = 0; i < n; i++) {
                float ph = face_frac1(t, S->speed, (double)i / (double)S->count);
                face_sprite_c(fb, spr(FACE_SPR_STEAM), C->cx + (i % 2 ? S->dx : -S->dx) + face_osc(t, S->sway_freq, (double)i) * S->sway,
                              C->y - S->dy - ph * S->rise, face_fade_in(ph, S->fade_in, S->fade_out), 1);
            }
        }
    }
    if (mask & FACE_OV_NOTES) {
        const face_p_overlays_notes_t *Nt = &O->notes;
        int n = (int)Nt->count;
        for (int i = 0; i < n; i++) {
            float ph = face_frac1(t, Nt->speed, (double)i / (double)Nt->count);
            face_sprite_c(fb, spr(i % 2 ? FACE_SPR_NOTE2 : FACE_SPR_NOTE),
                          R->x + R->w / 2 + Nt->dx + ph * Nt->drift + face_osc(t, Nt->sway_freq, (double)i) * Nt->sway,
                          R->y - ph * Nt->rise, face_fade_in(ph, Nt->fade_in, Nt->fade_out), 1);
        }
    }
    if (mask & FACE_OV_SPARKLE) {
        const face_p_overlays_sparkle_t *S = &O->sparkle;
        for (int i = 0; i < NELEM(S->spots); i++) {
            const float *sp = S->spots[i];
            const face_eye_frame_t *E = sp[0] < 0 ? L : R;
            float ph = face_frac1(t, S->speed, (double)i * (double)S->phase_step);
            if (ph < S->visible) {
                int which = ph < S->small_before || ph > S->small_after ? FACE_SPR_SPARK_S : FACE_SPR_SPARK_L;
                face_sprite_c(fb, spr(which), E->x + sp[0] * (E->w / 2 + sp[1]), E->y + sp[2] * E->h / 2 + sp[3], 1, 1);
            }
        }
    }
    if (mask & FACE_OV_TEAR) {
        const face_p_overlays_tear_t *T = &O->tear;
        float ph = face_frac1(t, T->speed, 0);
        face_sprite_c(fb, spr(FACE_SPR_DROP), L->x - L->w / 2 + T->dx, L->y + L->h / 2 + T->dy + ph * ph * T->fall,
                      ph > T->fade ? (1 - ph) / (1 - T->fade) : 1, 1);
    }
    if (mask & FACE_OV_SWEAT) {
        const face_p_overlays_sweat_t *S = &O->sweat;
        float ph = face_frac1(t, S->speed, 0);
        face_sprite_c(fb, spr(FACE_SPR_DROP), R->x + R->w / 2 + S->dx, R->y - R->h / 2 + S->dy + ph * S->fall,
                      face_fade_in(ph, S->fade_in, S->fade_out), 1);
    }
    if (mask & FACE_OV_ZZZ) {
        const face_p_overlays_zzz_t *Z = &O->zzz;
        int n = (int)Z->count;
        for (int i = 0; i < n; i++) {
            float ph = face_frac1(t, Z->speed, (double)i / (double)Z->count);
            face_sprite_c(fb, spr(FACE_SPR_Z), R->x + R->w / 2 + ph * Z->dx, R->y - Z->dy - ph * Z->rise,
                          face_fade_in(ph, Z->fade_in, Z->fade_out), ph > Z->big_after ? (int)Z->big : 1);
        }
    }
    if (mask & FACE_OV_HEARTS) {
        const face_p_overlays_hearts_t *H = &O->hearts;
        for (int i = 0; i < NELEM(H->xs); i++) {
            float ph = face_frac1(t, H->speed, (double)i * (double)H->phase_step);
            face_sprite_c(fb, spr(FACE_SPR_HEART), H->xs[i] + face_osc(t, H->sway_freq, (double)i) * H->sway,
                          H->y0 - ph * H->rise, face_fade_in(ph, H->fade_in, H->fade_out), 1);
        }
    }
    if (mask & FACE_OV_QUESTION) {
        const face_p_overlays_question_t *Q = &O->question;
        face_sprite_c(fb, spr(FACE_SPR_Q), R->x + R->w / 2 + Q->dx,
                      face_max2(Q->top_min, R->y - R->h / 2 - Q->gap) + face_osc(t, Q->bob_freq, 0) * Q->bob,
                      1, (int)Q->scale);
    }
    if (mask & FACE_OV_EXCLAIM) {
        const face_p_overlays_exclaim_t *X = &O->exclaim;
        if (d > X->delay && (d > X->steady || face_step_of((double)d, X->blink_freq, 2) == 0))
            face_sprite_c(fb, spr(FACE_SPR_EX), R->x + R->w / 2 + X->dx,
                          face_max2(X->top_min, R->y - R->h / 2 - X->gap), 1, (int)X->scale);
    }
    if (mask & FACE_OV_ANGER) {
        const face_p_overlays_anger_t *A = &O->anger;
        face_sprite_c(fb, spr(FACE_SPR_ANGER), R->x + R->w / 2 + A->dx,
                      face_max2(A->top_min, R->y - R->h / 2 - A->gap) + (float)face_step_of(t, A->flick_freq, 2), 1, 1);
    }
    if (mask & FACE_OV_BLUSH) {
        const face_p_overlays_blush_t *B = &O->blush;
        face_hatch_ellipse(fb, L->x - B->dx, L->y + L->h / 2 + B->dy, B->rx, B->ry, (int)B->hatch);
        face_hatch_ellipse(fb, R->x + B->dx, R->y + R->h / 2 + B->dy, B->rx, B->ry, (int)B->hatch);
    }
    if (mask & FACE_OV_DOTS) {
        const face_p_overlays_dots_t *D = &O->dots;
        int shown = face_step_of(t, D->freq, (int)D->cycle);
        for (int i = 0; i < (int)D->count; i++)
            if (shown > i)
                face_dot(fb, R->x + R->w / 2 + D->dx + (float)i * D->step, R->y - R->h / 2 - D->dy, D->r, 1);
    }
    if (mask & FACE_OV_EQ) {
        const face_p_overlays_eq_t *Q = &O->eq;
        for (int i = 0; i < (int)Q->bars; i++) {
            float hgt = Q->min_h + mic * (Q->base + Q->wave * face_osc(t, Q->freq, (double)i * (double)Q->phase_step)) * Q->height;
            face_fill_round_rect(fb, Q->x0 + (float)i * Q->step, Q->bottom - hgt, Q->w, hgt, Q->r, 1);
        }
    }
    if (mask & FACE_OV_SPINNER) {
        const face_p_overlays_spinner_t *S = &O->spinner;
        int slots = (int)S->slots, head = face_step_of(t, S->freq, slots);
        for (int age = 0; age < NELEM(S->radii); age++) {
            float a = (float)((head - age + slots) % slots) / (float)slots * FACE_TWO_PI_F;
            face_dot(fb, S->cx + cosf(a) * S->rx, S->cy + sinf(a) * S->ry, S->radii[age], 1);
        }
    }
    if (mask & FACE_OV_FINGER) {
        /* A hand flips the bird: it shoots in from the right edge with an overshoot
         * (ease-out-back), and every pump_period it jabs up twice */
        const face_p_overlays_finger_t *F = &O->finger;
        const face_sprite_t *P = spr(FACE_SPR_FINGER);
        float q = face_min2(1, d / F->in) - 1;
        float e = 1 + (F->back + 1) * q * q * q + F->back * q * q;
        double u = fmod(t, (double)F->pump_period);
        float pump = u < (double)F->pump_dur ? F->pump * fabsf(sinf((float)(FACE_TWO_PI_D * u / (double)F->pump_dur))) : 0;
        face_sprite(fb, P, F->x - (float)P->w / 2 + F->from * (1 - e), F->bottom - (float)P->h - pump, 1, 1, 1);
    }
    if (mask & FACE_OV_GRAWLIX) {
        /* Swearing: a row of grawlix above the eyes; at every step each slot turns into
         * another symbol and hops. Slots are 2 symbols apart, so neighbours never match */
        const face_p_overlays_grawlix_t *G = &O->grawlix;
        static const int glyphs[5] = { FACE_SPR_G_HASH, FACE_SPR_G_AT, FACE_SPR_G_DOLLAR, FACE_SPR_G_PCT, FACE_SPR_G_BANG };
        int s = face_step_of(t, G->freq, NELEM(glyphs)), n = (int)G->count;
        for (int i = 0; i < n; i++)
            face_sprite_c(fb, spr(glyphs[(s + 2 * i) % NELEM(glyphs)]), G->x + ((float)i - (G->count - 1) / 2) * G->step,
                          G->y - (float)((s + i) % 2) * G->hop, 1, (int)G->scale);
    }
    if (mask & FACE_OV_SHIVER) {
        /* Comic tremble marks beside the outer edges of the eyes, rattling sideways */
        const face_p_overlays_shiver_t *S = &O->shiver;
        float j = (float)face_step_of(t, S->freq, 2) * S->jitter;
        face_sprite_c(fb, spr(FACE_SPR_SHIVER_L), L->x - L->w / 2 - S->dx - j, L->y, 1, 1);
        face_sprite_c(fb, spr(FACE_SPR_SHIVER_R), R->x + R->w / 2 + S->dx + j, R->y, 1, 1);
    }
    if (mask & FACE_OV_EW) {
        const face_p_overlays_ew_t *E = &O->ew;
        face_sprite_c(fb, spr(FACE_SPR_EW), E->x + (float)face_step_of(t, E->freq, 2) * E->shudder, E->y, 1, (int)E->scale);
    }
    if (mask & FACE_OV_CHECK) {
        /* A check mark pops up beside the right eye once the nods are over (delay >= nod.dur):
         * small at first, then full size */
        const face_p_overlays_check_t *C = &O->check;
        if (d > C->delay)
            face_sprite_c(fb, spr(FACE_SPR_CHECK), R->x + R->w / 2 + C->dx, face_max2(C->top_min, R->y - R->h / 2 - C->gap), 1,
                          d > C->delay + C->pop ? (int)C->scale : 1);
    }
}

/* Mouth: opening is the speech level 0..1 */
void face_draw_mouth(uint8_t *fb, float e)
{
    const face_p_overlays_mouth_t *M = &FACE_P.overlays.mouth;
    float mh = M->h0 + e * M->h, mw = M->w0 + e * M->w;
    face_fill_round_rect(fb, M->cx - mw / 2, M->cy - mh / 2, mw, face_max2(M->h_min, mh), face_min2(M->r_max, mh / 2), 1);
}
