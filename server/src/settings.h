/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Every setting of the server. Filled from the defaults, then the --config
 * file, then the command line. The password is never one of them. */
#ifndef IVNC_SETTINGS_H
#define IVNC_SETTINGS_H

#include "flow_window.h"

/* software encoding is held to MAX_SOFTWARE_FPS */
enum { DEFAULT_PORT = 5900, DEFAULT_FPS = 20, MAX_FPS = 30, MAX_SOFTWARE_FPS = 20 };

/* Quality: the highest JPEG quality sent for each choice */
enum { QUALITY_FAST = 50, QUALITY_BALANCED = 75, QUALITY_SHARP = 92 };

struct settings {
    int enabled;     /* Enabled: without it a --config run exits at once */
    int port;        /* Port */
    int fps;         /* FPS */
    int half;        /* Scale: 1 or 0.5; -1 if not chosen: see half_size() */
    int view_only;   /* ViewOnly */
    int lan;         /* AllowLAN */
    int quality;     /* Quality: "fast", "balanced" or "sharp" */
    int hardware;    /* HardwareVideo: H.264 by the hardware encoder */
    int network;     /* Network: enum flow_network; -1 if not given (command line) */
};

struct settings settings_defaults(void);
/* The choice made, or half size on screens with more pixels than 1024x768. */
int half_size(const struct settings *s, int width, int height);
/* A missing or unreadable file leaves the defaults (disabled). A value of the
 * wrong type or out of range takes the safe choice for its key. */
void settings_from_file(struct settings *s, const char *path);

#endif
