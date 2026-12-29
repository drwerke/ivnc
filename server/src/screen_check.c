/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The NEON and C frame functions must give the same results. Run on the device
 * by "ivncd bench" and on the PC, with a stand-in for NEON, by the tests. */
#include "screen.h"

#include <stdlib.h>
#include <string.h>

enum { RECTS = 64 };

/* NEON against C, and C against what a quarter turn is */
static int same_rotation(const uint32_t *in, int w, int h)
{
    size_t bytes = (size_t)w * h * 4;
    uint32_t *a = malloc(bytes), *b = malloc(bytes);
    int ok = a && b;
    if (ok) {
        memset(a, 0, bytes);
        memset(b, 0, bytes);
        screen_rotate(in, w, h, a);
        screen_rotate_c(in, w, h, b);
        ok = !memcmp(a, b, bytes);
        for (int y = 0; ok && y < w; y++)          /* the output is h x w */
            for (int x = 0; ok && x < h; x++)
                ok = a[(size_t)y * h + x] == in[(size_t)x * w + (w - 1 - y)];
    }
    free(a);
    free(b);
    return ok;
}

static uint32_t next_random(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static int same_update(const uint32_t *next, const uint32_t *old, int w, int h, int max)
{
    size_t bytes = (size_t)w * h * 4;
    uint32_t *a = malloc(bytes), *b = malloc(bytes);
    struct rect ra[RECTS], rb[RECTS];
    int ok = a && b;
    if (ok) {
        memcpy(a, old, bytes);
        memcpy(b, old, bytes);
        int na = screen_update(next, a, w, h, ra, max);
        int nb = screen_update_c(next, b, w, h, rb, max);
        ok = na == nb && !memcmp(a, b, bytes) && !memcmp(a, next, bytes) &&
             !memcmp(ra, rb, (size_t)na * sizeof *ra);
    }
    free(a);
    free(b);
    return ok;
}

int screen_check(unsigned seed, int rounds)
{
    static const int sizes[][2] = {
        { 320, 480 }, { 160, 240 }, { 16, 16 }, { 17, 3 }, { 2, 2 }, { 35, 21 }, { 1, 1 },
        { 100, 36 }, { 33, 70 }, { 512, 384 },
    };
    uint32_t state = seed | 1;
    int failures = 0;
    for (int round = 0; round < rounds; round++) {
        int count = sizeof sizes / sizeof *sizes;
        int w = sizes[round % count][0], h = sizes[round % count][1];
        size_t n = (size_t)w * h, bytes = n * 4;
        uint32_t *frame = malloc(bytes), *old = malloc(bytes);
        uint32_t *half = malloc(bytes), *half_c = malloc(bytes);
        if (!frame || !old || !half || !half_c) {
            free(frame);
            free(old);
            free(half);
            free(half_c);
            return failures + 1;
        }
        for (size_t i = 0; i < n; i++)
            frame[i] = old[i] = next_random(&state);

        memset(half, 0, bytes);
        memset(half_c, 0, bytes);
        screen_halve(frame, w, h, half);
        screen_halve_c(frame, w, h, half_c);
        failures += memcmp(half, half_c, bytes) != 0;

        failures += !same_rotation(frame, w, h);

        failures += !same_update(frame, old, w, h, RECTS);       /* no change */
        for (int i = next_random(&state) % 6; i >= 0; i--)       /* a few bits */
            frame[next_random(&state) % n] ^= 1u << (next_random(&state) % 32);
        failures += !same_update(frame, old, w, h, RECTS);
        failures += !same_update(frame, old, w, h, 1);

        /* black, then one coloured bit; the unused byte does not count */
        for (size_t i = 0; i < n; i++)
            frame[i] = next_random(&state) & 0xff000000u;
        failures += !screen_is_black(frame, w, h) || !screen_is_black_c(frame, w, h);
        frame[next_random(&state) % n] |= 1u << (next_random(&state) % 24);
        failures += screen_is_black(frame, w, h) || screen_is_black_c(frame, w, h);

        free(frame);
        free(old);
        free(half);
        free(half_c);
    }
    return failures;
}
