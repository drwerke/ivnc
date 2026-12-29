/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Device side of the server: CoreAnimation render server, hardware scaler and
 * IOHIDEvent. */
#include "backend.h"
#include "hid.h"
#include "ios_keyboard.h"
#include "ios_video.h"
#include "screen.h"
#include "surface.h"

#include <mach/mach_time.h>
#include <stdlib.h>

/* what kIOSurfaceAcceleratorSymmetricTransformKey takes for a quarter turn
 * counterclockwise (tried on an iPad 4 with iOS 6.1.3) */
enum { TURN_COUNTERCLOCKWISE = 7 };

static struct options opts;
static struct source src;
static int is_open;

/* The panel as it is mounted; 'rotated' if that is sideways. */
static int panel_w, panel_h, rotated;
/* Frames for the software encoders are turned and halved by the CPU. The
 * hardware encoder takes a surface: for it the scaler turns and scales into
 * 'out', which only needs doing when something is to be encoded. */
static int half_frames, scaled;
static SurfaceRef out;
static void *scaler;
static CFMutableDictionaryRef scaler_options;
static int (*transfer)(void *, SurfaceRef, SurfaceRef, CFDictionaryRef, void *, void *);
static uint32_t *full, *temp;
static int no_scaler;

uint64_t mono_us(void)
{
    return (uint64_t)(ticks_ms(mach_absolute_time()) * 1000);
}

uint64_t mono_ms(void)
{
    return (uint64_t)ticks_ms(mach_absolute_time());
}

/* A panel with as many pixels as a Retina one or more: halving goes through the
 * scaler, which also gives the encoder a surface. The 3GS keeps halving with the
 * CPU, as it always did. */
static int large_panel(void)
{
    return (long)panel_w * panel_h >= 640L * 960;
}

static int needs_transform(int half)
{
    return rotated || (half && large_panel());
}

SurfaceRef ios_render_surface(void)
{
    if (!is_open)
        return NULL;
    if (!rotated && !half_frames)
        return src.surface;
    return ios_transform(src.surface);
}

int ios_transformed(int *width, int *height)
{
    if (!scaled)
        return 0;
    *width = panel_w;
    *height = panel_h;
    return 1;
}

SurfaceRef ios_transform(SurfaceRef panel)
{
    if (!scaled)
        return NULL;
    /* the last two arguments are not needed by every version of it */
    int kr = transfer(scaler, panel, out, scaler_options, NULL, NULL);
    if (kr) {
        fprintf(stderr, "hardware scaler failed: 0x%x\n", kr);
        return NULL;
    }
    return out;
}

static void scaler_close(void)
{
    if (out)
        CFRelease(out);
    if (scaler_options)
        CFRelease(scaler_options);
    if (scaler)
        CFRelease(scaler);
    out = NULL;
    scaler_options = NULL;
    scaler = NULL;
    scaled = 0;
}

static int scaler_open(int width, int height)
{
    int (*create)(CFAllocatorRef, uint32_t, void **) =
        load_sym(FW_IOSURFACE, "IOSurfaceAcceleratorCreate");
    CFStringRef *turn = load_sym(FW_IOSURFACE, "kIOSurfaceAcceleratorSymmetricTransformKey");
    CFStringRef *fast = find_sym(FW_IOSURFACE, "kIOSurfaceAcceleratorForceMaxSpeedKey");
    transfer = load_sym(FW_IOSURFACE, "IOSurfaceAcceleratorTransferSurface");
    if (!create || !turn || !transfer || create(NULL, 0, &scaler) || !scaler)
        return 0;
    scaler_options = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    out = create_surface(width, height, 0);
    if (!scaler_options || !out)
        return 0;
    if (rotated) {
        int value = TURN_COUNTERCLOCKWISE;
        CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &value);
        CFDictionarySetValue(scaler_options, *turn, number);
        CFRelease(number);
    }
    if (fast)
        CFDictionarySetValue(scaler_options, *fast, kCFBooleanTrue);
    scaled = 1;
    return 1;
}

int cap_init(int *width, int *height)
{
    if (!load_surface_api() ||
        !load_sym(FW_QUARTZCORE, "CARenderServerRenderDisplay"))
        return 0;
    display_size(&opts, &panel_w, &panel_h);
    opts.width = panel_w;
    opts.height = panel_h;
    /* iPads have their panel mounted sideways: the picture of an upright
     * interface has its top on the right */
    rotated = panel_w > panel_h;
    *width = rotated ? panel_h : panel_w;
    *height = rotated ? panel_w : panel_h;
    return 1;
}

int cap_video(int half)
{
    /* turned or halved by the CPU, there is no surface for the encoder */
    if (!half && !rotated)
        return 1;
    return !no_scaler && (rotated || large_panel());
}

/* A private surface is tried first; a global one (readable by any process that
 * knows its id) only if the render server leaves the private one untouched. */
int cap_open(int half)
{
    if (is_open)
        return 1;
    if (source_open(&src, &opts, "render") != EXIT_OK)
        return 0;
    if (src.bpp != 4 || src.width != opts.width || src.height != opts.height) {
        fputs("unexpected render surface layout\n", stderr);
        source_close(&src);
        return 0;
    }
    half_frames = half;
    int width = rotated ? panel_h : panel_w, height = rotated ? panel_w : panel_h;
    if (needs_transform(half) && !scaler_open(half ? width / 2 : width,
                                              half ? height / 2 : height)) {
        fputs("no hardware scaler: no hardware video\n", stderr);
        scaler_close();
        no_scaler = 1;
    }
    if (half || rotated) {
        /* A large panel is read straight out of the surface; otherwise, and if
         * its rows are padded, from a packed copy. */
        int direct = large_panel() &&
                     surf.GetBytesPerRow(src.surface) == (size_t)panel_w * 4;
        full = direct ? NULL : malloc((size_t)panel_w * panel_h * 4);
        temp = half && rotated ? malloc((size_t)(panel_w / 2) * (panel_h / 2) * 4) : NULL;
        if ((!direct && !full) || (half && rotated && !temp)) {
            free(full);
            free(temp);
            full = temp = NULL;
            scaler_close();
            source_close(&src);
            return 0;
        }
    }
    is_open = 1;
    return 1;
}

int cap_frame(uint32_t *pixels)
{
    if (!is_open)
        return 0;
    src.render(0, CFSTR("LCD"), src.surface, 0, 0);
    if (!half_frames && !rotated)
        return source_read(&src, (unsigned char *)pixels);
    if (full) {
        if (!source_read(&src, (unsigned char *)full))
            return 0;
        screen_transform(full, panel_w, panel_h, half_frames, rotated, temp, pixels);
        return 1;
    }
    if (surf.Lock(src.surface, LOCK_READONLY, NULL)) {
        fputs("IOSurfaceLock failed\n", stderr);
        return 0;
    }
    const uint32_t *base = surf.GetBaseAddress(src.surface);
    if (base)
        screen_transform(base, panel_w, panel_h, half_frames, rotated, temp, pixels);
    surf.Unlock(src.surface, LOCK_READONLY, NULL);
    return base != NULL;
}

void cap_close(void)
{
    if (is_open)
        source_close(&src);
    scaler_close();
    free(full);
    free(temp);
    full = temp = NULL;
    is_open = 0;
}

/* The assertion goes away with the process, however it ends. */
void power_hold(int on)
{
    static uint32_t id;
    static int held;
    if (on == held)
        return;
    int (*create)(CFStringRef, uint32_t, CFStringRef, uint32_t *) =
        find_sym(FW_IOKIT, "IOPMAssertionCreateWithName");
    int (*release)(uint32_t) = find_sym(FW_IOKIT, "IOPMAssertionRelease");
    if (!on) {
        if (release)
            release(id);
        held = 0;
        return;
    }
    int kr = create && release ?
        create(CFSTR("PreventUserIdleSystemSleep"), 255 /* on */,
               CFSTR("ivncd: a viewer is connected"), &id) : -1;
    if (kr) {
        fprintf(stderr, "warning: cannot keep the device awake (0x%x): it may sleep "
                "during the session\n", kr);
        return;
    }
    held = 1;
}

int inj_init(void)
{
    hid_sender = HID_DEFAULT_SENDER;
    return hid_load();
}

void inj_touch(float x, float y, int phase)
{
    hid_touch(x, y, phase != TOUCH_UP,
              phase == TOUCH_MOVE ? MASK_POSITION : MASK_RANGE | MASK_TOUCH);
}

void inj_key(int page, int usage, int down)
{
    if (page == PAGE_KEYBOARD)
        keyboard_prepare();
    hid_key(page, usage, down);
}

void inj_close(void)
{
    inj_keyboard_idle();
    hid_close();
}
