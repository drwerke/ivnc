/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Defaults and validation of the settings. */
#include "settings.h"
#include "config.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

struct settings settings_defaults(void)
{
    return (struct settings){ .port = DEFAULT_PORT, .fps = DEFAULT_FPS,
                              .quality = QUALITY_BALANCED, .half = -1,
                              .hardware = 1, .network = FLOW_AUTO };
}

int half_size(const struct settings *s, int width, int height)
{
    return s->half >= 0 ? s->half : (long)width * height > 1024L * 768;
}

static int whole(struct cfg_value v, int min, int max, int fallback)
{
    if (v.kind != CFG_NUMBER || !(v.number >= min && v.number <= max) ||
        v.number != (int)v.number)
        return fallback;
    return (int)v.number;
}

/* true only for a real boolean true */
static int yes(struct cfg_value v)
{
    return v.kind == CFG_BOOL && v.number == 1;
}

void settings_from_file(struct settings *s, const char *path)
{
    enum { ENABLED, PORT, FPS, SCALE, VIEW_ONLY, ALLOW_LAN, QUALITY, HARDWARE, NETWORK, KEYS };
    static const char *const keys[KEYS] = {
        "Enabled", "Port", "FPS", "Scale", "ViewOnly", "AllowLAN", "Quality",
        "HardwareVideo", "Network"
    };
    struct cfg_value v[KEYS];
    int ok = config_read(path, keys, KEYS, v);
    if (!ok) {
        usleep(300 * 1000);      /* it may have been caught half written */
        ok = config_read(path, keys, KEYS, v);
    }
    if (!ok) {
        fputs("configuration missing or not readable: disabled\n", stderr);
        return;
    }
    static const char *const expected[KEYS] = {
        "a boolean", "1..65535", "1..30", "1 or 0.5", "a boolean", "a boolean",
        "fast, balanced or sharp", "a boolean",
        "auto, fast or slow"
    };
    int bad[KEYS] = { 0 };
    int quality = 0;
    if (v[QUALITY].kind == CFG_STRING)
        quality = !strcmp(v[QUALITY].string, "fast") ? QUALITY_FAST :
                  !strcmp(v[QUALITY].string, "balanced") ? QUALITY_BALANCED :
                  !strcmp(v[QUALITY].string, "sharp") ? QUALITY_SHARP : 0;
    int network = -1;
    if (v[NETWORK].kind == CFG_STRING)
        network = !strcmp(v[NETWORK].string, "auto") ? FLOW_AUTO :
                  !strcmp(v[NETWORK].string, "fast") ? FLOW_FAST :
                  !strcmp(v[NETWORK].string, "slow") ? FLOW_SLOW : -1;
    for (int i = 0; i < KEYS; i++) {
        if (v[i].kind == CFG_ABSENT)
            continue;
        if (i == ENABLED || i == VIEW_ONLY || i == ALLOW_LAN || i == HARDWARE)
            bad[i] = v[i].kind != CFG_BOOL;
        else if (i == SCALE)
            bad[i] = v[i].kind != CFG_NUMBER || (v[i].number != 1 && v[i].number != 0.5);
        else if (i == QUALITY)
            bad[i] = !quality;
        else if (i == NETWORK)
            bad[i] = network < 0;
        else
            bad[i] = whole(v[i], 1, i == PORT ? 65535 : MAX_FPS, 0) == 0;
        if (bad[i])
            fprintf(stderr, "configuration: %s is not %s, using the safe default\n",
                    keys[i], expected[i]);
    }
    s->enabled = yes(v[ENABLED]);
    s->port = whole(v[PORT], 1, 65535, s->port);
    s->fps = whole(v[FPS], 1, MAX_FPS, s->fps);
    if (v[SCALE].kind == CFG_NUMBER && !bad[SCALE])
        s->half = v[SCALE].number == 0.5;
    /* a broken ViewOnly must not give control of the device away */
    s->view_only = yes(v[VIEW_ONLY]) || bad[VIEW_ONLY];
    s->lan = yes(v[ALLOW_LAN]);
    /* absent means on; anything but a true boolean means the software encoders */
    s->hardware = v[HARDWARE].kind == CFG_ABSENT || yes(v[HARDWARE]);
    if (quality)
        s->quality = quality;
    s->network = network < 0 ? FLOW_AUTO : network;
}
