/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The conversion to Annex B, with good and broken input. */
#include "annexb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { printf("annexb: line %d failed\n", __LINE__); return 1; } } while (0)

int main(void)
{
    static const uint8_t avcc[] = { 1, 66, 0, 30, 0xff, 0xe1, 0, 3, 0x67, 1, 2,
                                    1, 0, 2, 0x68, 3 };
    static const uint8_t frame[] = { 0, 0, 0, 2, 0x65, 9, 0, 0, 0, 1, 0x06 };
    uint8_t out[64];
    int size = 0;
    CHECK(annexb_headers(avcc, sizeof avcc, &size, out, sizeof out) == 13 && size == 4);
    CHECK(!memcmp(out, "\0\0\0\1\x67\1\2\0\0\0\1\x68\3", 13));
    CHECK(annexb_frame(frame, sizeof frame, 4, out, sizeof out) == 11);
    CHECK(!memcmp(out, "\0\0\0\1\x65\x09\0\0\0\1\x06", 11));
    /* every truncation is refused, or gives whole units only; no room too */
    for (size_t n = 0; n < sizeof avcc; n++) {
        uint8_t *copy = malloc(n + !n);
        memcpy(copy, avcc, n);
        CHECK(annexb_headers(copy, n, &size, out, sizeof out) == -1);
        free(copy);
    }
    for (size_t n = 0; n < sizeof frame; n++) {
        uint8_t *copy = malloc(n + !n);
        memcpy(copy, frame, n);
        long got = annexb_frame(copy, n, 4, out, sizeof out);
        CHECK(got == -1 || (n == 6 && got == 6));
        free(copy);
    }
    for (size_t room = 0; room < 11; room++)
        CHECK(annexb_frame(frame, sizeof frame, 4, out, room) == -1);
    CHECK(annexb_headers(avcc, sizeof avcc, &size, out, 12) == -1);
    CHECK(annexb_frame((const uint8_t *)"\xff\xff\xff\xff\1", 5, 4, out, sizeof out) == -1);
    CHECK(annexb_frame((const uint8_t *)"\0\0\0\0", 4, 4, out, sizeof out) == -1);
    CHECK(annexb_frame(frame, sizeof frame, 5, out, sizeof out) == -1);
    puts("annexb: ok");
    return 0;
}
