/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Device side of the server: CoreAnimation render server and IOHIDEvent. */
#include "backend.h"
#include "hid.h"
#include "ios_keyboard.h"
#include "ios_video.h"
#include "surface.h"

#include <mach/mach_time.h>

static struct options opts;
static struct source src;
static int is_open;

uint64_t mono_us(void)
{
    return (uint64_t)(ticks_ms(mach_absolute_time()) * 1000);
}

SurfaceRef ios_render_surface(void)
{
    return is_open ? src.surface : NULL;
}

uint64_t mono_ms(void)
{
    return (uint64_t)ticks_ms(mach_absolute_time());
}

int cap_init(int *width, int *height)
{
    if (!load_surface_api() ||
        !load_sym(FW_QUARTZCORE, "CARenderServerRenderDisplay"))
        return 0;
    display_size(&opts, width, height);
    opts.width = *width;
    opts.height = *height;
    return 1;
}

/* A private surface is tried first; a global one (readable by any process that
 * knows its id) only if the render server leaves the private one untouched. */
int cap_open(void)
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
    is_open = 1;
    return 1;
}

int cap_frame(uint32_t *pixels)
{
    if (!is_open)
        return 0;
    src.render(0, CFSTR("LCD"), src.surface, 0, 0);
    return source_read(&src, (unsigned char *)pixels);
}

void cap_close(void)
{
    if (is_open)
        source_close(&src);
    is_open = 0;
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
