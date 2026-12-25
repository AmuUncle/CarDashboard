/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Internal helpers of the core, shared by face.c, face_model.c, face_overlays.c and tests. */
#ifndef FACE_INTERNAL_H
#define FACE_INTERNAL_H

#include <math.h>
#include "robot_face.h"
#include "face_presets.h"

#define FACE_PI_D 3.14159265358979323846
#define FACE_TWO_PI_D (2.0 * FACE_PI_D)
#define FACE_PI_F ((float)FACE_PI_D)
#define FACE_TWO_PI_F ((float)FACE_TWO_PI_D)

/* Fields of face_eye_t.p */
enum { EX, EY, EW, EH, ER, ELT, ERT, ELB, E_COUNT };

/* Comparisons instead of fmaxf/fminf: NaN behaves the same as in the JS twin */
static inline float face_pos(float x) { return x > 0.0f ? x : 0.0f; }
static inline float face_max2(float a, float b) { return a > b ? a : b; }
static inline float face_min2(float a, float b) { return a < b ? a : b; }
static inline float face_clamp(float x, float lo, float hi) { return x > lo ? (x < hi ? x : hi) : lo; }

/* Phase from absolute time: the multiplication and modulo reduction are done in double, otherwise
 * after a day of uptime t*f in float loses fractions of a radian. After that it is float */
static inline float face_ang(double t, float f, double ph) { return (float)fmod(t * (double)f + ph, FACE_TWO_PI_D); }
static inline float face_osc(double t, float f, double ph) { return sinf(face_ang(t, f, ph)); }
static inline float face_frac1(double t, float f, double off) { return (float)fmod(t * (double)f + off, 1.0); }
static inline int face_step_of(double t, float f, int n) { return (int)fmod(floor(t * (double)f), (double)n); }

/* Eye in the frame: shape accounting for gaze, motion, blink */
typedef struct {
    uint8_t shape;
    int8_t side;
    float x, y, w, h, r, lt, rt, lb;
} face_eye_frame_t;

/* Initialization with a given start time, for long-uptime and comparison tests */
void face_init_time(face_t *f, uint32_t seed, double t0);
void face_eyes_frame(const face_t *f, face_eye_frame_t out[2]);
/* The layer shown now: state, activity or emotion */
const face_layer_t *face_shown(const face_t *f);

#endif
