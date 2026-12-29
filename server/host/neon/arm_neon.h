/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Scalar stand-in for the few NEON intrinsics screen.c uses, so that its logic
 * runs under the sanitizers on the PC. Little endian, like the device. */
#ifndef IVNC_NEON_SHIM_H
#define IVNC_NEON_SHIM_H

#include <stdint.h>
#include <string.h>

typedef struct { uint32_t v[4]; } uint32x4_t;
typedef struct { uint32_t v[2]; } uint32x2_t;
typedef struct { uint8_t v[16]; } uint8x16_t;
typedef struct { uint8_t v[8]; } uint8x8_t;
typedef struct { uint16_t v[8]; } uint16x8_t;
typedef struct { uint32x4_t val[2]; } uint32x4x2_t;

#define SHIM static inline
#define LANES(n) for (int i = 0; i < n; i++)

SHIM uint32x4_t vld1q_u32(const uint32_t *p) { uint32x4_t r; memcpy(r.v, p, 16); return r; }
SHIM void vst1q_u32(uint32_t *p, uint32x4_t a) { memcpy(p, a.v, 16); }
SHIM uint32x4x2_t vld2q_u32(const uint32_t *p)
{
    uint32x4x2_t r;
    LANES(4) { r.val[0].v[i] = p[2 * i]; r.val[1].v[i] = p[2 * i + 1]; }
    return r;
}
SHIM uint32x4_t vdupq_n_u32(uint32_t x) { uint32x4_t r; LANES(4) r.v[i] = x; return r; }
SHIM uint32x4_t vaddq_u32(uint32x4_t a, uint32x4_t b) { LANES(4) a.v[i] += b.v[i]; return a; }
SHIM uint32x4_t vsubq_u32(uint32x4_t a, uint32x4_t b) { LANES(4) a.v[i] -= b.v[i]; return a; }
SHIM uint32x4_t vmulq_n_u32(uint32x4_t a, uint32_t b) { LANES(4) a.v[i] *= b; return a; }
SHIM uint32x4_t vceqq_u32(uint32x4_t a, uint32x4_t b)
{
    LANES(4) a.v[i] = a.v[i] == b.v[i] ? 0xffffffffu : 0;
    return a;
}
SHIM uint32x4_t veorq_u32(uint32x4_t a, uint32x4_t b) { LANES(4) a.v[i] ^= b.v[i]; return a; }
SHIM uint32x4_t vorrq_u32(uint32x4_t a, uint32x4_t b) { LANES(4) a.v[i] |= b.v[i]; return a; }
SHIM uint32x4_t vandq_u32(uint32x4_t a, uint32x4_t b) { LANES(4) a.v[i] &= b.v[i]; return a; }
SHIM uint32x2_t vorr_u32(uint32x2_t a, uint32x2_t b) { LANES(2) a.v[i] |= b.v[i]; return a; }
SHIM uint32x2_t vget_low_u32(uint32x4_t a) { uint32x2_t r = { { a.v[0], a.v[1] } }; return r; }
SHIM uint32x2_t vget_high_u32(uint32x4_t a) { uint32x2_t r = { { a.v[2], a.v[3] } }; return r; }
#define vget_lane_u32(a, n) ((a).v[n])
SHIM uint32x4_t vcombine_u32(uint32x2_t a, uint32x2_t b)
{
    uint32x4_t r = { { a.v[0], a.v[1], b.v[0], b.v[1] } };
    return r;
}
SHIM uint32x4x2_t vtrnq_u32(uint32x4_t a, uint32x4_t b)
{
    uint32x4x2_t r = { { { { a.v[0], b.v[0], a.v[2], b.v[2] } },
                         { { a.v[1], b.v[1], a.v[3], b.v[3] } } } };
    return r;
}
SHIM uint8x16_t vreinterpretq_u8_u32(uint32x4_t a)
{
    uint8x16_t r;
    memcpy(r.v, a.v, 16);
    return r;
}
SHIM uint32x4_t vreinterpretq_u32_u8(uint8x16_t a)
{
    uint32x4_t r;
    memcpy(r.v, a.v, 16);
    return r;
}
SHIM uint8x8_t vget_low_u8(uint8x16_t a) { uint8x8_t r; memcpy(r.v, a.v, 8); return r; }
SHIM uint8x8_t vget_high_u8(uint8x16_t a) { uint8x8_t r; memcpy(r.v, a.v + 8, 8); return r; }
SHIM uint16x8_t vaddl_u8(uint8x8_t a, uint8x8_t b)
{
    uint16x8_t r;
    LANES(8) r.v[i] = (uint16_t)(a.v[i] + b.v[i]);
    return r;
}
SHIM uint16x8_t vaddq_u16(uint16x8_t a, uint16x8_t b)
{
    LANES(8) a.v[i] = (uint16_t)(a.v[i] + b.v[i]);
    return a;
}
SHIM uint8x8_t vshrn_n_u16(uint16x8_t a, int bits)
{
    uint8x8_t r;
    LANES(8) r.v[i] = (uint8_t)(a.v[i] >> bits);
    return r;
}
SHIM uint8x16_t vcombine_u8(uint8x8_t a, uint8x8_t b)
{
    uint8x16_t r;
    memcpy(r.v, a.v, 8);
    memcpy(r.v + 8, b.v, 8);
    return r;
}

#undef LANES
#undef SHIM

#endif
