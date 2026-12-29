/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Frame handling: halving, tile comparison, black detection. */
#ifndef IVNC_SCREEN_H
#define IVNC_SCREEN_H

#include <stdint.h>

struct rect { int x, y, w, h; };

/* out is (width / 2) x (height / 2), each pixel the mean of four */
void screen_halve(const uint32_t *in, int width, int height, uint32_t *out);
/* copies the 16x16 tiles of 'next' that differ into 'fb' and describes them
 * with at most 'max' (>= 1) merged rectangles; returns how many */
int screen_update(const uint32_t *next, uint32_t *fb, int width, int height,
                  struct rect *rects, int max);
int screen_is_black(const uint32_t *pixels, int width, int height);

/* The three above use NEON where there is any; these are the plain C versions
 * they must agree with. */
void screen_halve_c(const uint32_t *in, int width, int height, uint32_t *out);
int screen_update_c(const uint32_t *next, uint32_t *fb, int width, int height,
                    struct rect *rects, int max);
int screen_is_black_c(const uint32_t *pixels, int width, int height);
int screen_uses_neon(void);

/* compares both on random frames; returns the number of differences found */
int screen_check(unsigned seed, int rounds);

#endif
