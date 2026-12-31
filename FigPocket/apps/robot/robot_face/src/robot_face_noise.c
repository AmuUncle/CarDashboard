/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* Random number generator and Perlin noise. Equal seeds give equal numbers
 * in C and JS (js/noise.js): frame comparison between the two relies on this. */
#include <math.h>
#include "face_noise.h"

/* fmix32 from MurmurHash3: spreads neighbouring seeds (1, 2, 3 ...) across the whole range;
 * otherwise the first xorshift outputs from a small seed are small too */
static uint32_t mix32(uint32_t s)
{
    s ^= s >> 16; s *= 0x85EBCA6Bu;
    s ^= s >> 13; s *= 0xC2B2AE35u;
    s ^= s >> 16;
    return s;
}

void face_rng_init(uint32_t *x, uint32_t seed)
{
    *x = mix32(seed);
    if (*x == 0) *x = 0x9E3779B9u; /* zero is a fixed point of xorshift */
}

uint32_t face_rng_next(uint32_t *x)
{
    uint32_t v = *x;
    v ^= v << 13; v ^= v >> 17; v ^= v << 5;
    *x = v;
    return v;
}

/* Top 24 bits: the number is exactly representable in both float and double,
 * so comparisons against thresholds agree in C and JS */
float face_rng_float(uint32_t *x)
{
    return (float)(face_rng_next(x) >> 8) * (1.0f / 16777216.0f);
}

/* Integer arithmetic: floor(u*n) in float could round up at the edge */
uint32_t face_rng_below(uint32_t *x, uint32_t n)
{
    return (uint32_t)(((uint64_t)(face_rng_next(x) >> 8) * n) >> 24);
}

uint32_t face_hash_u16(int32_t i, int32_t seed)
{
    uint32_t h = (uint32_t)i * 374761393u ^ ((uint32_t)seed + 1u) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return h & 0xFFFFu;
}

float face_hash1(int32_t i, int32_t seed) { return (float)face_hash_u16(i, seed) / 32767.5f - 1.0f; }

/* 1-D Perlin noise with quintic smoothing: 0 at integer points, |p| <= 1.
 * Cell index and fraction are double: the argument grows with uptime */
float face_perlin1(double x, int32_t seed)
{
    double fl = floor(x);
    int32_t i = (int32_t)fl;
    float f = (float)(x - fl);
    float u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    return (face_hash1(i, seed) * f * (1.0f - u) + face_hash1(i + 1, seed) * (f - 1.0f) * u) * 2.0f;
}
