/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* robot-face: robot facial expressions for a 128x64 1-bit-per-pixel screen.
 *
 * A frame is 1024 bytes in SSD1306 page format (fb[(y >> 3) * 128 + x], bit y & 7):
 * it can be sent to the display without conversion. Face state is a face_t allocated
 * by the caller; there is no malloc, and several faces may exist at once.
 *
 *   face_t face;
 *   face_init(&face, seed);
 *   face_set_emotion(&face, FACE_EMO_HAPPY);
 *   every frame: face_tick(&face, 1.0f / 30); face_render(&face, fb);
 *
 * face_t is not thread-safe: if a protocol task calls set_* while a display task calls
 * tick and render, guard all calls for one face with a single mutex.
 *
 * There are three layers: emotion, state and activity. LISTENING, THINKING and ERROR replace
 * the face with their own; the activity is visible only in IDLE and covers the emotion;
 * otherwise the emotion is shown.
 * The JS twin is the ES module js/robot-face.js: the same calls and seed give the same
 * frames (within the comparison tolerance, see README). */
#ifndef ROBOT_FACE_H
#define ROBOT_FACE_H

#include <stdbool.h>
#include <stdint.h>
#include "robot_face_ids.h"

#define ROBOT_FACE_VERSION "0.3.1"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool blink;            /* blinking and saccades */
    bool asym;             /* eyes close to different depths */
    bool drift;            /* slow gaze drift */
    bool arousal_springs;  /* movements are snappier when aroused, softer when drowsy */
    bool mouth;            /* mouth follows the speech level in the SPEAKING state */
    float motion_scale;    /* amplitude of face motion: 1 as designed, 0 motionless */
} face_options_t;

/* ---- internal: do not touch the fields below, their layout may change ---- */
typedef struct {
    float p[8];            /* x, y, w, h, r, upper lids left/right, bottom cut */
    uint8_t shape;
} face_eye_t;

typedef struct {
    double start;
    uint8_t to, swapped, active;
} face_trans_t;

typedef struct {
    const struct face_def *def; /* NULL: custom point */
    int16_t id;                 /* emotion or state id; -1: custom point */
    float va[2];
    uint32_t overlays;
    uint8_t motion, gaze;
} face_layer_t;

typedef struct face {
    uint32_t rng;
    /* Absolute times are double: a float at a 1/30 s step loses precision after a day
      * of uptime and stalls after ~12 days. Everything else is float */
    double t, layer_start, next_blink, blink_at, next_glance, glance_until;
    face_options_t opts;
    uint8_t state, double_blink;
    face_layer_t emo, st, act; /* act.def == NULL: no activity */
    float va[2], va_target[2];
    face_eye_t cur[2], vel[2], tgt[2];
    face_trans_t trans[2];
    float look[6];         /* x, y, vx, vy, target x, target y */
    float depth[2];
    float mic, mic_target, speech;
    float jit[2];
    float va_phase;        /* accumulated phase of the V-A breathing */
} face_t;
/* ---- end of internal ---- */

face_options_t face_default_options(void);
void face_init(face_t *f, uint32_t seed);
void face_set_options(face_t *f, const face_options_t *o);

/* An emotion sets the eye expression, its own overlays and motion */
void face_set_emotion(face_t *f, face_emotion_t e);
/* An emotion with its own feature at another point of the V-A plane */
void face_set_emotion_va(face_t *f, face_emotion_t e, float v, float a);
bool face_set_emotion_name(face_t *f, const char *name);
/* Custom V-A point: rectangular eyes without an emotion feature */
void face_set_va(face_t *f, float v, float a);

/* LISTENING, THINKING, ERROR temporarily replace the emotion with their own face; SPEAKING adds
 * a mouth over the emotion; IDLE brings the emotion back */
void face_set_state(face_t *f, face_state_t s);
void face_set_speech_level(face_t *f, float level); /* 0..1, audio envelope -> mouth */
void face_set_mic_level(face_t *f, float level);    /* 0..1, bars in "listening" */

/* Override the overlays and motion of the face currently shown */
void face_set_overlays(face_t *f, uint32_t mask);   /* FACE_OV_* bits, extra bits are dropped */
void face_set_motion(face_t *f, face_motion_t m);

/* Idle activity: its own face, prop and gaze. Visible only in IDLE; other states hide it
 * but do not clear it. FACE_ACT_NONE means no activity, the emotion is shown. Repeating the same
 * activity changes nothing: the animation does not restart. Screen brightness is up to the firmware */
void face_set_activity(face_t *f, face_activity_t a);
bool face_set_activity_name(face_t *f, const char *name); /* "none" also returns true */

void face_tick(face_t *f, float dt);                /* dt in seconds; <= 0 or NaN does nothing */
void face_render(const face_t *f, uint8_t fb[FACE_FB_SIZE]);
/* PLAN-022 stage 2 (figOS round screen): render with FACE_SS× supersampling and write per-source-
 * pixel coverage 0..16 into cov[FACE_W*FACE_H] instead of a 1 bpp buffer. Returns 1 on success; 0
 * if the supersampling grid could not be allocated (the caller should fall back to a hard draw). */
#define FACE_COV_FULL 16   /* == FACE_SS*FACE_SS in robot_face_draw.c: a fully covered source pixel */
int face_render_cov(const face_t *f, uint8_t cov[FACE_W * FACE_H]);
/* Free the supersampling grid (call when the robot dial is switched away). */
void face_cov_release(void);

bool face_emotion_from_name(const char *name, face_emotion_t *out);
bool face_state_from_name(const char *name, face_state_t *out);
bool face_activity_from_name(const char *name, face_activity_t *out);
/* Emoji -> emotion: ignores U+FE0F and skin tone, the longest prefix match wins */
bool face_emotion_from_emoji(const char *utf8, face_emotion_t *out);
const char *face_emotion_name(face_emotion_t e);    /* NULL if out of range */
const char *face_state_name(face_state_t s);
const char *face_activity_name(face_activity_t a);  /* "none" for FACE_ACT_NONE, NULL if out of range */

#ifdef __cplusplus
}
#endif

#endif
