/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Face model: the twin of js/model.js: V-A plane, eye targets, blinking, motion. */
#ifndef FACE_MODEL_H
#define FACE_MODEL_H

#include "face_internal.h"

typedef struct {
    float ox, oy, sx, sy, tilt;
} face_motion_out_t;

void face_va_face(float v, float a, float out[FACE_K_COUNT]);
void face_eye_target(const face_def_t *def, float v, float a, int side, face_eye_t *out);
float face_blink_closed(float b, float a);
float face_va_freq(float a);
void face_motion_at(int motion, double t, float d, float v, float a, const float jit[2], float scale,
                    float va_phase, face_motion_out_t *o);

/* A rare event with no state and no face RNG: in period k the event occurs if
 * face_hash_u16(k, seed) < p*65536. Returns seconds since the period start, or -1. Time is double:
 * the comparison with the event boundary must match JS even after a week of uptime */
double face_event_at(double t, float period, float p, float seed);
float face_smooth01(float x);
float face_edge_in(double u, float dur, float edge); /* 0 at the edges of the dur window, 1 inside */
float face_sip_level(double t);                      /* tea sip 0..1 */

/* A layer's gaze: target (x, y) instead of saccades if own, and each eye's squint 0..1 */
typedef struct {
    bool own;
    float x, y, lid[2];
} face_gaze_out_t;
void face_gaze_at(int gaze, double t, double d, face_gaze_out_t *g);

/* Face motion at the current moment (for the frame and tests) */
struct face;
void face_motion_of(const struct face *f, face_motion_out_t *m);

void face_draw_overlays(uint8_t *fb, uint32_t mask, const face_eye_frame_t *L, const face_eye_frame_t *R,
                        double t, float d, float mic);
void face_draw_mouth(uint8_t *fb, float e);

#endif
