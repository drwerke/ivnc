/* SPDX-License-Identifier: GPL-3.0-or-later */
/* AVC configuration record and length prefixed samples to Annex B. */
#include "annexb.h"

#include <string.h>

static const uint8_t start_code[4] = { 0, 0, 0, 1 };

static long put(uint8_t *out, size_t room, long at, const uint8_t *nal, size_t len)
{
    if (room - at < sizeof start_code || room - at - sizeof start_code < len)
        return -1;
    memcpy(out + at, start_code, sizeof start_code);
    memcpy(out + at + sizeof start_code, nal, len);
    return at + (long)(sizeof start_code + len);
}

long annexb_headers(const uint8_t *avcc, size_t len, int *length_size,
                    uint8_t *out, size_t room)
{
    if (len < 7 || avcc[0] != 1)
        return -1;
    *length_size = (avcc[4] & 3) + 1;
    size_t p = 5;
    long at = 0;
    for (int set = 0; set < 2; set++) {       /* SPS, then PPS */
        if (p >= len)
            return -1;
        int count = avcc[p++] & (set ? 255 : 31);
        if (!count)
            return -1;
        while (count--) {
            if (len - p < 2)
                return -1;
            size_t n = (size_t)avcc[p] << 8 | avcc[p + 1];
            p += 2;
            if (!n || n > len - p || (at = put(out, room, at, avcc + p, n)) < 0)
                return -1;
            p += n;
        }
    }
    return at;
}

long annexb_frame(const uint8_t *data, size_t len, int length_size,
                  uint8_t *out, size_t room)
{
    long at = 0;
    size_t p = 0;
    if (length_size < 1 || length_size > 4)
        return -1;
    while (p < len) {
        if (len - p < (size_t)length_size)
            return -1;
        size_t n = 0;
        for (int i = 0; i < length_size; i++)
            n = n << 8 | data[p++];
        if (!n || n > len - p || (at = put(out, room, at, data + p, n)) < 0)
            return -1;
        p += n;
    }
    return at ? at : -1;
}
