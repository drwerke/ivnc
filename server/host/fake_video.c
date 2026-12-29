/* SPDX-License-Identifier: GPL-3.0-or-later */
/* A stand-in for the hardware encoder that writes real H.264: every macroblock
 * is sent as raw samples (I_PCM), so any decoder gives back the picture. The
 * output goes through the same conversion to Annex B as on the device.
 * $IVNC_FAKE_VIDEO names a file that may say "no" (no encoder), "break" (it
 * fails) or "nofb" (no framebuffer). $IVNC_FAKE_HOLE names a file with two row
 * numbers: the framebuffer shows black between them, as it does where the
 * hardware composes a camera preview or a film. */
#include "annexb.h"
#include "backend.h"
#include "fake.h"
#include "screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int width, height, is_open, frame_number;
static uint32_t *screen;
static uint64_t last_hash;

static int told(const char *what)
{
    const char *path = getenv("IVNC_FAKE_VIDEO");
    FILE *f = path ? fopen(path, "r") : NULL;
    char text[16] = { 0 };
    if (!f)
        return 0;
    if (!fgets(text, sizeof text, f))
        text[0] = 0;
    fclose(f);
    return !strncmp(text, what, strlen(what));
}

/* ---- bits ---- */

struct bits {
    uint8_t *p;
    size_t len;
    unsigned acc, n, zeros;
};

/* a byte of a NAL unit, with emulation prevention */
static void byte(struct bits *b, unsigned v)
{
    if (b->zeros >= 2 && v <= 3) {
        b->p[b->len++] = 3;
        b->zeros = 0;
    }
    b->p[b->len++] = v;
    b->zeros = v ? 0 : b->zeros + 1;
}

static void put(struct bits *b, unsigned value, int n)
{
    while (n--) {
        b->acc = b->acc << 1 | (value >> n & 1);
        if (++b->n == 8) {
            byte(b, b->acc & 255);
            b->n = b->acc = 0;
        }
    }
}

static void ue(struct bits *b, unsigned v)
{
    int n = 0;
    while ((v + 1) >> (n + 1))
        n++;
    put(b, 0, n);
    put(b, v + 1, n + 1);
}

static void finish(struct bits *b)
{
    put(b, 1, 1);
    while (b->n)
        put(b, 0, 1);
}

static size_t parameter_sets(uint8_t *avcc)
{
    uint8_t sps[32], pps[32];
    struct bits s = { .p = sps }, p = { .p = pps };
    byte(&s, 0x67);
    put(&s, 66, 8);                 /* baseline */
    put(&s, 0xc0, 8);
    put(&s, 30, 8);
    ue(&s, 0);                      /* sps id */
    ue(&s, 0);                      /* 4 bits of frame number */
    ue(&s, 2);                      /* picture order follows frame number */
    ue(&s, 1);                      /* one reference frame */
    put(&s, 0, 1);
    ue(&s, (width + 15) / 16 - 1);
    ue(&s, (height + 15) / 16 - 1);
    put(&s, 1, 1);                  /* frames only */
    put(&s, 1, 1);
    int right = ((width + 15) / 16 * 16 - width) / 2;
    int bottom = ((height + 15) / 16 * 16 - height) / 2;
    put(&s, right || bottom, 1);
    if (right || bottom) {
        ue(&s, 0);
        ue(&s, right);
        ue(&s, 0);
        ue(&s, bottom);
    }
    put(&s, 0, 1);                  /* no VUI: BT.601, limited range */
    finish(&s);

    byte(&p, 0x68);
    ue(&p, 0);
    ue(&p, 0);
    put(&p, 0, 2);
    ue(&p, 0);
    ue(&p, 0);
    ue(&p, 0);
    put(&p, 0, 3);
    ue(&p, 0);                      /* qp, qs and chroma offset: se(0) */
    ue(&p, 0);
    ue(&p, 0);
    put(&p, 4, 3);                  /* deblocking control present */
    finish(&p);

    uint8_t *a = avcc;
    memcpy(a, "\1\102\300\36\377\341", 6);
    a += 6;
    *a++ = 0;
    *a++ = s.len;
    memcpy(a, sps, s.len);
    a += s.len;
    *a++ = 1;
    *a++ = 0;
    *a++ = p.len;
    memcpy(a, pps, p.len);
    a += p.len;
    return a - avcc;
}

static void punch_hole(void)
{
    const char *path = getenv("IVNC_FAKE_HOLE");
    FILE *f = path ? fopen(path, "r") : NULL;
    int from, to;
    if (!f)
        return;
    if (fscanf(f, "%d %d", &from, &to) == 2 && from >= 0 && from < to && to <= height)
        memset(screen + (size_t)from * width, 0, (size_t)(to - from) * width * 4);
    fclose(f);
}

static int clamp(int v)
{
    return v < 1 ? 1 : v > 255 ? 255 : v;
}

/* one slice: an IDR, or a P slice with every macroblock raw */
static size_t slice(uint8_t *out, int idr)
{
    struct bits b = { .p = out };
    byte(&b, idr ? 0x65 : 0x41);
    ue(&b, 0);                      /* first macroblock */
    ue(&b, idr ? 7 : 5);            /* I or P */
    ue(&b, 0);                      /* pps id */
    put(&b, frame_number & 15, 4);
    if (idr) {
        ue(&b, 0);                  /* idr id */
        put(&b, 0, 2);
    } else {
        put(&b, 0, 3);              /* no override, reordering or marking */
    }
    ue(&b, 0);                      /* qp delta */
    ue(&b, 1);                      /* no deblocking */
    for (int my = 0; my < (height + 15) / 16; my++)
        for (int mx = 0; mx < (width + 15) / 16; mx++) {
            if (!idr)
                ue(&b, 0);          /* none skipped */
            ue(&b, idr ? 25 : 30);  /* I_PCM */
            while (b.n)
                put(&b, 0, 1);
            int u[64] = { 0 }, v[64] = { 0 };
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) {
                    int sx = mx * 16 + x, sy = my * 16 + y;
                    uint32_t c = screen[(sy < height ? sy : height - 1) * width +
                                        (sx < width ? sx : width - 1)];
                    int blue = c & 255, green = c >> 8 & 255, red = c >> 16 & 255;
                    byte(&b, clamp(16 + ((66 * red + 129 * green + 25 * blue + 128) >> 8)));
                    int at = y / 2 * 8 + x / 2;
                    u[at] += 128 + ((-38 * red - 74 * green + 112 * blue + 128) >> 8);
                    v[at] += 128 + ((112 * red - 94 * green - 18 * blue + 128) >> 8);
                }
            for (int i = 0; i < 64; i++)
                byte(&b, clamp(u[i] / 4));
            for (int i = 0; i < 64; i++)
                byte(&b, clamp(v[i] / 4));
        }
    finish(&b);
    return b.len;
}

int video_open(int w, int h, int bitrate, int fps)
{
    char text[64];
    if (told("no"))
        return 0;
    width = w;
    height = h;
    screen = malloc((size_t)w * h * 4);
    is_open = screen != NULL;
    frame_number = 0;
    last_hash = 0;
    snprintf(text, sizeof text, "video open %d %d", bitrate, fps);
    fake_note(text);
    return is_open;
}

int video_frame(int source, int max_black, struct video_out *out)
{
    size_t pixels = (size_t)width * height;
    out->hash_us = 0;
    out->black = 0;
    if (!is_open || told("break"))
        return -1;
    if (source == CAP_FB) {
        if (told("nofb"))
            return -2;
        const char *other = getenv("IVNC_FAKE_FB");
        if (!(other && fake_read(other, screen, pixels)) && !fake_screen(screen, pixels))
            return -1;
        punch_hole();
        screen_sample(screen, (size_t)width * 4, width, height, 4, &out->black);
    } else if (!fake_screen(screen, pixels)) {
        return -1;
    }
    uint64_t hash = 1469598103934665603u;
    for (size_t i = 0; i < pixels; i++)
        hash = (hash ^ screen[i]) * 1099511628211u;
    if (source == CAP_FB && hash == last_hash && max_black >= 0)
        return 0;
    if (source == CAP_FB && out->black > max_black)
        return -3;
    last_hash = hash;

    size_t room = pixels * 2 + 65536;
    uint8_t *raw = malloc(room), *annexb = NULL, avcc[96];
    static uint8_t *last;
    free(last);
    last = annexb = malloc(room);
    if (!raw || !annexb)
        return -1;
    int idr = frame_number == 0, length_size = 4;
    size_t n = slice(raw + 4, idr);
    raw[0] = n >> 24;
    raw[1] = n >> 16;
    raw[2] = n >> 8;
    raw[3] = n;
    long head = 0;
    if (idr)
        head = annexb_headers(avcc, parameter_sets(avcc), &length_size, annexb, room);
    long body = head < 0 ? -1 : annexb_frame(raw, n + 4, length_size, annexb + head, room - head);
    free(raw);
    if (body < 0)
        return -1;
    frame_number++;
    *out = (struct video_out){ annexb, (size_t)(head + body), idr, 0, out->black };
    fake_note(source == CAP_FB ? "video fb" : idr ? "video key" : "video render");
    return 1;
}

void video_close(void)
{
    if (is_open)
        fake_note("video close");
    is_open = 0;
    free(screen);
    screen = NULL;
}
