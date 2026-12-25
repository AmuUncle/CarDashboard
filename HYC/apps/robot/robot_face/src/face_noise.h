/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Random number generator and Perlin noise: the twin of js/noise.js. */
#ifndef FACE_NOISE_H
#define FACE_NOISE_H

#include <stdint.h>

/* RNG state is one 32-bit word, stored in face_t */
void face_rng_init(uint32_t *x, uint32_t seed);
uint32_t face_rng_next(uint32_t *x);
float face_rng_float(uint32_t *x);              /* [0, 1), exactly 24 bits */
uint32_t face_rng_below(uint32_t *x, uint32_t n); /* [0, n), integer arithmetic */

/* Node -> 16 bits. Events compare the integer value (face_event_at): one boundary in C and JS */
uint32_t face_hash_u16(int32_t i, int32_t seed);
float face_hash1(int32_t i, int32_t seed);       /* node -> [-1, 1] */
float face_perlin1(double x, int32_t seed);      /* cell and fraction in double, then float */

#endif
