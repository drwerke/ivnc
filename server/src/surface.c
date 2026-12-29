/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Screen capture source, shared by the probe and the server. */
#include "surface.h"

#include <string.h>

struct surface_api surf;

int load_surface_api(void)
{
#define S(field, name) if (!(surf.field = load_sym(FW_IOSURFACE, name))) return 0
    S(Create, "IOSurfaceCreate");
    S(GetWidth, "IOSurfaceGetWidth");
    S(GetHeight, "IOSurfaceGetHeight");
    S(GetBytesPerRow, "IOSurfaceGetBytesPerRow");
    S(GetBytesPerElement, "IOSurfaceGetBytesPerElement");
    S(GetPixelFormat, "IOSurfaceGetPixelFormat");
    S(GetAllocSize, "IOSurfaceGetAllocSize");
    S(GetID, "IOSurfaceGetID");
    S(GetBaseAddress, "IOSurfaceGetBaseAddress");
    S(Lock, "IOSurfaceLock");
    S(Unlock, "IOSurfaceUnlock");
#undef S
    return 1;
}

const char *fourcc_name(uint32_t f, char out[12])
{
    int printable = 1;
    for (int i = 0; i < 4; i++) {
        out[i] = f >> (24 - 8 * i);
        if (out[i] < 32 || out[i] > 126)
            printable = 0;
    }
    out[4] = 0;
    if (!printable)
        snprintf(out, 12, "0x%08x", f);
    return out;
}

void describe(const char *label, SurfaceRef s)
{
    char fmt[12];
    printf("%s: %zux%zu format=%s bytes/element=%zu bytes/row=%zu alloc=%zu id=%u\n",
           label, surf.GetWidth(s), surf.GetHeight(s),
           fourcc_name(surf.GetPixelFormat(s), fmt), surf.GetBytesPerElement(s),
           surf.GetBytesPerRow(s), surf.GetAllocSize(s), surf.GetID(s));
}

/* ---- framebuffer ---- */

FramebufferRef open_framebuffer(void)
{
    int (*get_main)(FramebufferRef *) =
        load_sym(FW_IOMFB, "IOMobileFramebufferGetMainDisplay");
    if (!get_main)
        return NULL;
    FramebufferRef fb = NULL;
    int kr = get_main(&fb);
    if (kr || !fb) {
        fprintf(stderr, "IOMobileFramebufferGetMainDisplay failed: 0x%x\n", kr);
        return NULL;
    }
    return fb;
}

SurfaceRef framebuffer_layer(FramebufferRef fb, int layer, int *kr_out)
{
    int (*get_layer)(FramebufferRef, int, SurfaceRef *) =
        load_sym(FW_IOMFB, "IOMobileFramebufferGetLayerDefaultSurface");
    SurfaceRef s = NULL;
    int kr = get_layer ? get_layer(fb, layer, &s) : -1;
    if (kr_out)
        *kr_out = kr;
    return kr ? NULL : s;
}

int display_size(const struct options *o, int *w, int *h)
{
    if (o->width) {
        *w = o->width;
        *h = o->height;
        return 1;
    }
    int (*get_size)(FramebufferRef, DisplaySize *) =
        find_sym(FW_IOMFB, "IOMobileFramebufferGetDisplaySize");
    FramebufferRef fb = get_size ? open_framebuffer() : NULL;
    DisplaySize size = { 0, 0 };
    if (fb && !get_size(fb, &size) && size.width >= 16 && size.width <= 2048 &&
        size.height >= 16 && size.height <= 2048) {
        *w = size.width;
        *h = size.height;
        return 1;
    }
    fputs("display size unknown, assuming 320x480 (override with --size)\n", stderr);
    *w = 320;
    *h = 480;
    return 1;
}

/* ---- capture source ---- */

static void set_int(CFMutableDictionaryRef d, const char *key, int value)
{
    CFStringRef *k = load_sym(FW_IOSURFACE, key);
    if (!k)
        return;
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);
    CFDictionarySetValue(d, *k, n);
    CFRelease(n);
}

SurfaceRef create_surface(int w, int h, int global)
{
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    int row = (w * 4 + 63) & ~63;
    set_int(d, "kIOSurfaceWidth", w);
    set_int(d, "kIOSurfaceHeight", h);
    set_int(d, "kIOSurfaceBytesPerElement", 4);
    set_int(d, "kIOSurfaceBytesPerRow", row);
    set_int(d, "kIOSurfaceAllocSize", row * h);
    set_int(d, "kIOSurfacePixelFormat", FOURCC('B', 'G', 'R', 'A'));
    if (global) {
        /* any process can look a global surface up by id: only when needed */
        CFStringRef *k = load_sym(FW_IOSURFACE, "kIOSurfaceIsGlobal");
        if (k)
            CFDictionarySetValue(d, *k, kCFBooleanTrue);
    }
    SurfaceRef s = surf.Create(d);
    CFRelease(d);
    if (!s)
        fputs("IOSurfaceCreate failed\n", stderr);
    return s;
}

#define SENTINEL 0x5a

/* Render once into a surface filled with a known byte: tells whether the
 * render server wrote anything at all. */
static int render_probe(struct source *src)
{
    size_t len = surf.GetBytesPerRow(src->surface) * src->height;
    if (surf.Lock(src->surface, 0, NULL))
        return -1;
    memset(surf.GetBaseAddress(src->surface), SENTINEL, len);
    surf.Unlock(src->surface, 0, NULL);
    src->render(0, CFSTR("LCD"), src->surface, 0, 0);
    if (surf.Lock(src->surface, LOCK_READONLY, NULL))
        return -1;
    const unsigned char *p = surf.GetBaseAddress(src->surface);
    size_t i = 0;
    while (i < len && p[i] == SENTINEL)
        i++;
    surf.Unlock(src->surface, LOCK_READONLY, NULL);
    return i < len;
}

int source_open(struct source *src, const struct options *o, const char *method)
{
    memset(src, 0, sizeof *src);
    if (strcmp(method, "render") && strcmp(method, "fb")) {
        fprintf(stderr, "unknown method '%s'\n", method);
        return EXIT_USAGE;
    }
    src->is_fb = !strcmp(method, "fb");
    if (!load_surface_api())
        return EXIT_MISSING;

    if (src->is_fb) {
        FramebufferRef fb = open_framebuffer();
        if (!fb)
            return EXIT_FAIL;
        int kr = 0, layer;
        for (layer = 0; layer < 4 && !src->surface; layer++)
            src->surface = framebuffer_layer(fb, layer, &kr);
        if (!src->surface) {
            fprintf(stderr, "no default surface on layers 0..3 (last 0x%x)\n", kr);
            return EXIT_FAIL;
        }
        printf("framebuffer layer %d\n", layer - 1);
        src->width = surf.GetWidth(src->surface);
        src->height = surf.GetHeight(src->surface);
    } else {
        src->render = load_sym(FW_QUARTZCORE, "CARenderServerRenderDisplay");
        if (!src->render)
            return EXIT_MISSING;
        display_size(o, &src->width, &src->height);
        src->global = o->global_surface;
        src->surface = create_surface(src->width, src->height, src->global);
        if (!src->surface)
            return EXIT_FAIL;
        int wrote = render_probe(src);
        if (wrote == 0 && !src->global) {
            puts("render left a private surface untouched, retrying with a global one");
            CFRelease(src->surface);
            src->global = 1;
            src->surface = create_surface(src->width, src->height, 1);
            if (!src->surface)
                return EXIT_FAIL;
            wrote = render_probe(src);
        }
        if (wrote != 1) {
            fputs(wrote ? "IOSurfaceLock failed\n"
                        : "CARenderServerRenderDisplay wrote nothing (entitlements?)\n", stderr);
            CFRelease(src->surface);
            return EXIT_FAIL;
        }
    }

    if (src->width < 1 || src->height < 1 || src->width > 2048 || src->height > 2048) {
        fprintf(stderr, "unexpected surface size %dx%d\n", src->width, src->height);
        return EXIT_FAIL;
    }
    src->format = surf.GetPixelFormat(src->surface);
    src->bpp = src->format == FOURCC('L', '5', '6', '5') ? 2 : 4;
    if (src->bpp == 4 && src->format != FOURCC('B', 'G', 'R', 'A') &&
        src->format != FOURCC('A', 'R', 'G', 'B') &&
        src->format != FOURCC('R', 'G', 'B', 'A')) {
        char fmt[12];
        fprintf(stderr, "unsupported pixel format %s\n", fourcc_name(src->format, fmt));
        if (!src->is_fb)
            CFRelease(src->surface);
        return EXIT_FAIL;
    }
    return EXIT_OK;
}

void source_close(struct source *src)
{
    if (!src->is_fb && src->surface)
        CFRelease(src->surface);
    src->surface = NULL;
}

int source_read(struct source *src, unsigned char *out)
{
    if (surf.Lock(src->surface, LOCK_READONLY, NULL)) {
        fputs("IOSurfaceLock failed\n", stderr);
        return 0;
    }
    const unsigned char *p = surf.GetBaseAddress(src->surface);
    size_t stride = surf.GetBytesPerRow(src->surface), row = src->width * src->bpp;
    for (int y = 0; p && y < src->height; y++)
        memcpy(out + y * row, p + y * stride, row);
    surf.Unlock(src->surface, LOCK_READONLY, NULL);
    return p != NULL;
}
