/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ivnc-probe: feasibility probe for a VNC server on iOS 6 (armv7). */
#ifndef IVNC_PROBE_COMMON_H
#define IVNC_PROBE_COMMON_H

#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>

enum { EXIT_OK = 0, EXIT_FAIL = 1, EXIT_USAGE = 2, EXIT_MISSING = 3 };

/* dlopen/dlsym; both print what is missing and return NULL */
void *load_sym(const char *framework, const char *name);   /* required */
void *find_sym(const char *framework, const char *name);   /* optional, silent */

#define FW_QUARTZCORE "/System/Library/Frameworks/QuartzCore.framework/QuartzCore"
#define FW_IOKIT "/System/Library/Frameworks/IOKit.framework/IOKit"
#define FW_IOSURFACE "/System/Library/PrivateFrameworks/IOSurface.framework/IOSurface"
#define FW_IOMFB "/System/Library/PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer"
#define FW_GS "/System/Library/PrivateFrameworks/GraphicsServices.framework/GraphicsServices"

uint64_t now_ticks(void);
double ticks_ms(uint64_t ticks);

struct options {
    int use_gs;          /* --gs */
    int dry_run;         /* --dry-run */
    int global_surface;  /* --global */
    int fps;             /* --fps N, 0 = unlimited */
    int hold_ms;         /* --hold N */
    int width, height;   /* --size WxH, 0 = ask the framebuffer */
    uint64_t sender;     /* --sender ID, 0 = leave unset */
};

int cmd_info(const struct options *o);
int cmd_shot(const struct options *o, const char *path, const char *method);
int cmd_bench(const struct options *o, const char *method, double seconds);
int cmd_tap(const struct options *o, float x, float y);
int cmd_drag(const struct options *o, float x1, float y1, float x2, float y2, int ms);
int cmd_button(const struct options *o, const char *which);
int cmd_key(const struct options *o, int ch);
int cmd_listen(const struct options *o, double seconds);

#endif
