/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 MaksV */
/* "Emoji -> emotion". The FACE_EMOJI table is already normalized by the generator and sorted
 * by length, so the first prefix match of the input is the longest one. */
#include <string.h>
#include "face_internal.h"

/* Strips U+FE0F (EF B8 8F), skin tones U+1F3FB..1F3FF (F0 9F 8F BB..BF) and a gender sign
 * joined by ZWJ: U+200D (E2 80 8D) followed by U+2640 or U+2642 (E2 99 80 / E2 99 82), so the man
 * and woman forms of a gesture are the gesture itself. Bytewise; every comparison stops at the
 * first mismatch, so nothing is read past the terminating NUL. Writes at most cap bytes: the tail
 * is not needed to compare a prefix. Broken UTF-8 is copied as is: it will not match the table */
static size_t normalize(const char *in, char *out, size_t cap)
{
    const unsigned char *s = (const unsigned char *)in;
    size_t n = 0;
    while (*s && n < cap) {
        if (s[0] == 0xEF && s[1] == 0xB8 && s[2] == 0x8F) { s += 3; continue; }
        if (s[0] == 0xE2 && s[1] == 0x80 && s[2] == 0x8D && s[3] == 0xE2 && s[4] == 0x99 &&
            (s[5] == 0x80 || s[5] == 0x82)) { s += 6; continue; }
        if (s[0] == 0xF0 && s[1] == 0x9F && s[2] == 0x8F && s[3] >= 0xBB && s[3] <= 0xBF) { s += 4; continue; }
        out[n++] = (char)*s++;
    }
    return n;
}

bool face_emotion_from_emoji(const char *utf8, face_emotion_t *out)
{
    char buf[FACE_EMOJI_MAX_LEN];
    if (!utf8) return false;
    size_t n = normalize(utf8, buf, sizeof buf);
    for (int i = 0; i < FACE_EMOJI_COUNT; i++) {
        const face_emoji_t *e = &FACE_EMOJI[i];
        if (e->len <= n && memcmp(buf, e->utf8, e->len) == 0) {
            if (out) *out = (face_emotion_t)e->emotion;
            return true;
        }
    }
    return false;
}
