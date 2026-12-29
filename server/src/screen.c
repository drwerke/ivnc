/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Frame handling: halving, rotation, tile comparison, black detection. */
#include "screen.h"

#include <stddef.h>
#include <string.h>

/* The NEON variants are also built on the PC, against a scalar stand-in for
 * arm_neon.h, so that their logic can be tested there. */
#if defined(__ARM_NEON__) || defined(__ARM_NEON) || defined(IVNC_NEON_SHIM)
#define HAVE_NEON 1
#include <arm_neon.h>
#endif

#define TILE 16

/* the mean of a 2x2 block; each of the four bytes rounds down */
static uint32_t mean4(const uint32_t *a, const uint32_t *b)
{
    /* four bytes at once: the high and low 6+2 bits are summed apart */
    uint32_t hi = ((a[0] >> 2) & 0x3f3f3f3f) + ((a[1] >> 2) & 0x3f3f3f3f) +
                  ((b[0] >> 2) & 0x3f3f3f3f) + ((b[1] >> 2) & 0x3f3f3f3f);
    uint32_t lo = (a[0] & 0x03030303) + (a[1] & 0x03030303) +
                  (b[0] & 0x03030303) + (b[1] & 0x03030303);
    return hi + ((lo >> 2) & 0x03030303);
}

void screen_halve_c(const uint32_t *in, int width, int height, uint32_t *out)
{
    for (int y = 0; y < height / 2; y++) {
        const uint32_t *a = in + (size_t)y * 2 * width, *b = a + width;
        for (int x = 0; x < width / 2; x++, a += 2, b += 2)
            *out++ = mean4(a, b);
    }
}

#ifdef HAVE_NEON
static void halve_neon(const uint32_t *in, int width, int height, uint32_t *out)
{
    for (int y = 0; y < height / 2; y++) {
        const uint32_t *a = in + (size_t)y * 2 * width, *b = a + width;
        int x = 0;
        for (; x + 4 <= width / 2; x += 4, a += 8, b += 8, out += 4) {
            /* even and odd pixels apart, then the four of a block are added */
            uint32x4x2_t top = vld2q_u32(a), low = vld2q_u32(b);
            uint8x16_t p = vreinterpretq_u8_u32(top.val[0]),
                       q = vreinterpretq_u8_u32(top.val[1]),
                       r = vreinterpretq_u8_u32(low.val[0]),
                       t = vreinterpretq_u8_u32(low.val[1]);
            uint16x8_t first = vaddq_u16(vaddl_u8(vget_low_u8(p), vget_low_u8(q)),
                                         vaddl_u8(vget_low_u8(r), vget_low_u8(t)));
            uint16x8_t second = vaddq_u16(vaddl_u8(vget_high_u8(p), vget_high_u8(q)),
                                          vaddl_u8(vget_high_u8(r), vget_high_u8(t)));
            vst1q_u32(out, vreinterpretq_u32_u8(vcombine_u8(vshrn_n_u16(first, 2),
                                                            vshrn_n_u16(second, 2))));
        }
        for (; x < width / 2; x++, a += 2, b += 2)
            *out++ = mean4(a, b);
    }
}
#endif

void screen_halve(const uint32_t *in, int width, int height, uint32_t *out)
{
#ifdef HAVE_NEON
    halve_neon(in, width, height, out);
#else
    screen_halve_c(in, width, height, out);
#endif
}

/* the pixels of 'in' from column x0 and row y0 to the end, one at a time */
static void rotate_part(const uint32_t *in, int width, int height, int x0, int x1,
                        int y0, uint32_t *out)
{
    for (int y = y0; y < height; y++)
        for (int x = x0; x < x1; x++)
            out[(size_t)(width - 1 - x) * height + y] = in[(size_t)y * width + x];
}

void screen_rotate_c(const uint32_t *in, int width, int height, uint32_t *out)
{
    rotate_part(in, width, height, 0, width, 0, out);
}

#ifdef HAVE_NEON
/* blocks of 4x4: two transposes of pairs, then the halves are put together */
static void rotate_neon(const uint32_t *in, int width, int height, uint32_t *out)
{
    int across = width & ~3, down = height & ~3;
    /* by tiles, so that the rows written stay in the cache */
    for (int ty = 0; ty < down; ty += TILE * 2)
        for (int tx = 0; tx < across; tx += TILE * 2)
            for (int y = ty; y < down && y < ty + TILE * 2; y += 4)
                for (int x = tx; x < across && x < tx + TILE * 2; x += 4) {
                    const uint32_t *p = in + (size_t)y * width + x;
                    uint32x4x2_t a = vtrnq_u32(vld1q_u32(p), vld1q_u32(p + width));
                    uint32x4x2_t b = vtrnq_u32(vld1q_u32(p + 2 * width),
                                               vld1q_u32(p + 3 * width));
                    /* the row of column x + 3, the highest of the four */
                    uint32_t *d = out + (size_t)(width - 4 - x) * height + y;
                    vst1q_u32(d, vcombine_u32(vget_high_u32(a.val[1]),
                                              vget_high_u32(b.val[1])));
                    vst1q_u32(d + height, vcombine_u32(vget_high_u32(a.val[0]),
                                                       vget_high_u32(b.val[0])));
                    vst1q_u32(d + 2 * height, vcombine_u32(vget_low_u32(a.val[1]),
                                                           vget_low_u32(b.val[1])));
                    vst1q_u32(d + 3 * height, vcombine_u32(vget_low_u32(a.val[0]),
                                                           vget_low_u32(b.val[0])));
                }
    rotate_part(in, width, height, across, width, 0, out);
    rotate_part(in, width, height, 0, across, down, out);
}
#endif

void screen_rotate(const uint32_t *in, int width, int height, uint32_t *out)
{
#ifdef HAVE_NEON
    rotate_neon(in, width, height, out);
#else
    screen_rotate_c(in, width, height, out);
#endif
}

void screen_transform(const uint32_t *in, int width, int height, int half, int rotate,
                      uint32_t *temp, uint32_t *out)
{
    if (half && rotate) {
        screen_halve(in, width, height, temp);
        screen_rotate(temp, width / 2, height / 2, out);
    } else if (half) {
        screen_halve(in, width, height, out);
    } else if (rotate) {
        screen_rotate(in, width, height, out);
    } else {
        memcpy(out, in, (size_t)width * height * 4);
    }
}

static void add_rect(struct rect *rects, int *n, int max, struct rect r)
{
    /* grow a rectangle of the row above with the same columns */
    for (int i = *n - 1; i >= 0; i--) {
        struct rect *p = &rects[i];
        if (p->x == r.x && p->w == r.w && p->y + p->h == r.y) {
            p->h += r.h;
            return;
        }
    }
    if (*n < max) {
        rects[(*n)++] = r;
        return;
    }
    /* out of room: the last one becomes the bounding box */
    struct rect *p = &rects[max - 1];
    int x2 = p->x + p->w > r.x + r.w ? p->x + p->w : r.x + r.w;
    int y2 = p->y + p->h > r.y + r.h ? p->y + p->h : r.y + r.h;
    p->x = p->x < r.x ? p->x : r.x;
    p->y = p->y < r.y ? p->y : r.y;
    p->w = x2 - p->x;
    p->h = y2 - p->y;
}

/* one row of a tile: copies it if it differs (or 'changed' already) */
static inline int row_c(const uint32_t *next, uint32_t *fb, int pixels, int changed)
{
    size_t bytes = (size_t)pixels * 4;
    if (changed || memcmp(next, fb, bytes)) {
        memcpy(fb, next, bytes);
        return 1;
    }
    return 0;
}

#ifdef HAVE_NEON
static inline int row_neon(const uint32_t *next, uint32_t *fb, int pixels, int changed)
{
    if (pixels != TILE)
        return row_c(next, fb, pixels, changed);
    uint32x4_t a = vld1q_u32(next), b = vld1q_u32(next + 4),
               c = vld1q_u32(next + 8), d = vld1q_u32(next + 12);
    if (!changed) {
        uint32x4_t x = vorrq_u32(
            vorrq_u32(veorq_u32(a, vld1q_u32(fb)), veorq_u32(b, vld1q_u32(fb + 4))),
            vorrq_u32(veorq_u32(c, vld1q_u32(fb + 8)), veorq_u32(d, vld1q_u32(fb + 12))));
        uint32x2_t half = vorr_u32(vget_low_u32(x), vget_high_u32(x));
        if (!(vget_lane_u32(half, 0) | vget_lane_u32(half, 1)))
            return 0;
    }
    vst1q_u32(fb, a);
    vst1q_u32(fb + 4, b);
    vst1q_u32(fb + 8, c);
    vst1q_u32(fb + 12, d);
    return 1;
}
#endif

typedef int (*row_fn)(const uint32_t *next, uint32_t *fb, int pixels, int changed);

static inline __attribute__((always_inline)) int
update(const uint32_t *next, uint32_t *fb, int width, int height,
       struct rect *rects, int max, row_fn row)
{
    int n = 0;
    for (int ty = 0; ty < height; ty += TILE) {
        int th = height - ty < TILE ? height - ty : TILE;
        int run = -1;
        for (int tx = 0; tx < width + TILE; tx += TILE) {
            int changed = 0;
            if (tx < width) {
                int pixels = width - tx < TILE ? width - tx : TILE;
                for (int y = ty; y < ty + th; y++) {
                    size_t at = (size_t)y * width + tx;
                    changed |= row(next + at, fb + at, pixels, changed);
                }
            }
            if (changed) {
                if (run < 0)
                    run = tx;
            } else if (run >= 0) {
                int end = tx < width ? tx : width;
                add_rect(rects, &n, max, (struct rect){ run, ty, end - run, th });
                run = -1;
            }
        }
    }
    return n;
}

int screen_update_c(const uint32_t *next, uint32_t *fb, int width, int height,
                    struct rect *rects, int max)
{
    return update(next, fb, width, height, rects, max, row_c);
}

int screen_update(const uint32_t *next, uint32_t *fb, int width, int height,
                  struct rect *rects, int max)
{
#ifdef HAVE_NEON
    return update(next, fb, width, height, rects, max, row_neon);
#else
    return update(next, fb, width, height, rects, max, row_c);
#endif
}

int screen_is_black_c(const uint32_t *pixels, int width, int height)
{
    for (size_t i = 0; i < (size_t)width * height; i++)
        if (pixels[i] & 0x00ffffff)
            return 0;
    return 1;
}

#ifdef HAVE_NEON
static int is_black_neon(const uint32_t *pixels, size_t count)
{
    const uint32x4_t colour = vdupq_n_u32(0x00ffffff);
    size_t i = 0;
    for (; i + 16 <= count; i += 16) {
        uint32x4_t x = vorrq_u32(
            vorrq_u32(vld1q_u32(pixels + i), vld1q_u32(pixels + i + 4)),
            vorrq_u32(vld1q_u32(pixels + i + 8), vld1q_u32(pixels + i + 12)));
        x = vandq_u32(x, colour);
        uint32x2_t half = vorr_u32(vget_low_u32(x), vget_high_u32(x));
        if (vget_lane_u32(half, 0) | vget_lane_u32(half, 1))
            return 0;
    }
    for (; i < count; i++)
        if (pixels[i] & 0x00ffffff)
            return 0;
    return 1;
}
#endif

int screen_is_black(const uint32_t *pixels, int width, int height)
{
#ifdef HAVE_NEON
    return is_black_neon(pixels, (size_t)width * height);
#else
    return screen_is_black_c(pixels, width, height);
#endif
}

static uint64_t mix(const uint32_t acc[4])
{
    return ((uint64_t)(acc[0] ^ acc[3] * 2654435761u) << 32) | (acc[1] ^ acc[2] * 40503u);
}

static int thousandths(uint32_t black, int width, int height, int step)
{
    long looked = (long)((height + step - 1) / step) * (width & ~3);
    return looked > 0 ? (int)(black * 1000ull / looked) : 0;
}

uint64_t screen_sample_c(const uint32_t *pixels, size_t stride, int width, int height,
                         int step, int *black)
{
    uint32_t acc[4] = { 1, 1, 1, 1 }, count = 0;
    for (int y = 0; y < height; y += step) {
        const uint32_t *row = (const uint32_t *)((const char *)pixels + y * stride);
        for (int x = 0; x + 4 <= width; x += 4)
            for (int i = 0; i < 4; i++) {
                uint32_t v = row[x + i];
                acc[i] = acc[i] * 31 + v;
                count += !(v & 0x00ffffff);
            }
    }
    *black = thousandths(count, width, height, step);
    return mix(acc);
}

#ifdef HAVE_NEON
static uint64_t sample_neon(const uint32_t *pixels, size_t stride, int width, int height,
                            int step, int *black)
{
    const uint32x4_t colour = vdupq_n_u32(0x00ffffff), zero = vdupq_n_u32(0);
    uint32x4_t acc = vdupq_n_u32(1), count = zero;
    for (int y = 0; y < height; y += step) {
        const uint32_t *row = (const uint32_t *)((const char *)pixels + y * stride);
        for (int x = 0; x + 4 <= width; x += 4) {
            uint32x4_t v = vld1q_u32(row + x);
            acc = vaddq_u32(vmulq_n_u32(acc, 31), v);
            /* a lane of all ones is -1 */
            count = vsubq_u32(count, vceqq_u32(vandq_u32(v, colour), zero));
        }
    }
    uint32_t a[4], c[4];
    vst1q_u32(a, acc);
    vst1q_u32(c, count);
    *black = thousandths(c[0] + c[1] + c[2] + c[3], width, height, step);
    return mix(a);
}
#endif

uint64_t screen_sample(const uint32_t *pixels, size_t stride, int width, int height,
                       int step, int *black)
{
#ifdef HAVE_NEON
    return sample_neon(pixels, stride, width, height, step, black);
#else
    return screen_sample_c(pixels, stride, width, height, step, black);
#endif
}

int screen_uses_neon(void)
{
#ifdef HAVE_NEON
    return 1;
#else
    return 0;
#endif
}
