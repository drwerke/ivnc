/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Screen capture: CoreAnimation render server or framebuffer surface. */
#ifndef IVNC_SURFACE_H
#define IVNC_SURFACE_H

#include "common.h"

#include <stddef.h>

/* Minimal declarations of the private functions, written from their names and
 * observed behaviour. They are only reached through dlsym. */
typedef struct __IOSurface *SurfaceRef;
typedef void *FramebufferRef;
typedef struct { float width, height; } DisplaySize;   /* CGSize on armv7 */

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))
#define LOCK_READONLY 1u

struct surface_api {
    SurfaceRef (*Create)(CFDictionaryRef);
    size_t (*GetWidth)(SurfaceRef);
    size_t (*GetHeight)(SurfaceRef);
    size_t (*GetBytesPerRow)(SurfaceRef);
    size_t (*GetBytesPerElement)(SurfaceRef);
    uint32_t (*GetPixelFormat)(SurfaceRef);
    size_t (*GetAllocSize)(SurfaceRef);
    uint32_t (*GetID)(SurfaceRef);
    void *(*GetBaseAddress)(SurfaceRef);
    int (*Lock)(SurfaceRef, uint32_t, uint32_t *);
    int (*Unlock)(SurfaceRef, uint32_t, uint32_t *);
};
extern struct surface_api surf;

struct source {
    int is_fb;
    int width, height, global;
    uint32_t format;
    size_t bpp;
    SurfaceRef surface;
    void (*render)(mach_port_t, CFStringRef, SurfaceRef, int, int);
};

int load_surface_api(void);
const char *fourcc_name(uint32_t f, char out[12]);
void describe(const char *label, SurfaceRef s);
FramebufferRef open_framebuffer(void);
/* the surface follows the Get rule: never release it */
SurfaceRef framebuffer_layer(FramebufferRef fb, int layer, int *kr_out);
int display_size(const struct options *o, int *w, int *h);
SurfaceRef create_surface(int w, int h, int global);
/* method is "render" or "fb"; returns an EXIT_* code */
int source_open(struct source *src, const struct options *o, const char *method);
void source_close(struct source *src);
/* copies the surface into a packed buffer (width * bpp per row) */
int source_read(struct source *src, unsigned char *out);

#endif
