/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC test stand-in for the device: the screen is read from the raw file
 * $IVNC_FAKE_SCREEN (320x480, B,G,R,X), everything done is appended to
 * $IVNC_FAKE_LOG. */
#include "backend.h"
#include "fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define W 320
#define H 480

uint64_t mono_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

uint64_t mono_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

void fake_note(const char *text)
{
    const char *path = getenv("IVNC_FAKE_LOG");
    FILE *f = path ? fopen(path, "a") : NULL;
    if (!f)
        return;
    fprintf(f, "%llu %s\n", (unsigned long long)mono_ms(), text);
    fclose(f);
}

int cap_init(int *width, int *height)
{
    *width = W;
    *height = H;
    return 1;
}

int cap_open(void)
{
    fake_note("cap open");
    return 1;
}

int fake_read(const char *path, uint32_t *pixels, size_t n)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    size_t got = fread(pixels, 4, n, f);
    fclose(f);
    return got == n;
}

int fake_screen(uint32_t *pixels, size_t n)
{
    const char *path = getenv("IVNC_FAKE_SCREEN");
    if (path)
        return fake_read(path, pixels, n);
    for (size_t i = 0; i < n; i++)
        pixels[i] = 0xff000000u | (uint32_t)(i * 37);
    return 1;
}

int cap_frame(uint32_t *pixels)
{
    fake_note("cap frame");
    return fake_screen(pixels, W * H);
}

void cap_close(void)
{
    fake_note("cap close");
}

/* the notification is stood in for by the file $IVNC_FAKE_NOTIFY */
static int notify_count(void)
{
    const char *path = getenv("IVNC_FAKE_NOTIFY");
    FILE *f = path ? fopen(path, "r") : NULL;
    int n = 0;
    if (!f)
        return 0;
    if (fscanf(f, "%d", &n) != 1)
        n = 0;
    fclose(f);
    return n;
}

static int seen;

void changes_watch(void)
{
    seen = notify_count();
}

int changes_pending(void)
{
    int n = notify_count();
    if (n == seen)
        return 0;
    seen = n;
    return 1;
}

void status_notify(void)
{
    fake_note("notify status");
}

int inj_init(void)
{
    return 1;
}

void inj_touch(float x, float y, int phase)
{
    static const char *const name[] = { "down", "move", "up" };
    char line[80];
    snprintf(line, sizeof line, "touch %s %.4f %.4f", name[phase], x, y);
    fake_note(line);
}

void inj_key(int page, int usage, int down)
{
    char line[80];
    snprintf(line, sizeof line, "key %x %x %d", page, usage, down);
    fake_note(line);
}

static int has_text;

int inj_keyboard(const char *method, int verbose)
{
    char all[] = KEYBOARD_METHODS, line[80];
    for (char *m = strtok(all, "|"); m; m = strtok(NULL, "|")) {
        if (strcmp(m, method))
            continue;
        has_text = !strncmp(method, "gs", 2);
        snprintf(line, sizeof line, "method %s", method);
        fake_note(line);
        if (verbose)
            printf("fake keyboard: %s\n", method);
        return 1;
    }
    return 0;
}

int inj_has_text(void)
{
    return has_text;
}

void inj_text(uint32_t codepoint)
{
    char line[80];
    snprintf(line, sizeof line, "text %x", (unsigned)codepoint);
    fake_note(line);
}

void inj_keyboard_idle(void)
{
}

void inj_close(void)
{
    fake_note("inj close");
}
