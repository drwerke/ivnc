/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Ways of delivering keyboard input on iOS 6. The HID ones differ in the
 * sender id or in telling the system that a hardware keyboard is there: iOS
 * 6.1.6 ignores them all. "gs" sends key events to the port of the frontmost
 * app and works, with any Unicode character. */
#include "backend.h"
#include "common.h"
#include "hid.h"
#include "ios_keyboard.h"

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

#define FW_GS "/System/Library/PrivateFrameworks/GraphicsServices.framework/GraphicsServices"
#define FW_SBS "/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices"

/* sender id seen on real Home button events */
#define HOME_SENDER 0x10000016aULL

enum { GS_KEY_DOWN = 10 };
enum { METHOD_HID, METHOD_HID_ATTACHED, METHOD_GS };

/* The record of a key event as iOS 6.1 reads it (checked on a 3GS): 52 bytes of
 * header, then the key code, three counted strings and the flags. */
struct key_text {
    uint16_t length, chars[24];
};
struct key_event {
    uint32_t type, subtype;
    float location[2], window_location[2];
    int32_t context;
    uint64_t timestamp;
    void *window;
    uint32_t flags, sender_pid, info_size;
    uint16_t key_code, reserved[3];
    struct key_text text, unmodified, shifted;
    uint16_t bits, keyboard;
};
#ifdef __arm__
_Static_assert(offsetof(struct key_event, key_code) == 52, "GSEventRecord layout");
_Static_assert(offsetof(struct key_event, text) == 60, "key text layout");
_Static_assert(offsetof(struct key_event, bits) == 210, "key flags layout");
#endif
#define KEY_INFO_SIZE 162

static struct {
    void (*send)(const void *record, mach_port_t port);
    mach_port_t (*named_port)(const char *name);
    Boolean (*attached)(void);
    void (*set_attached)(Boolean attached, uint8_t country);
    mach_port_t (*sbs_port)(void);
    void (*frontmost)(mach_port_t port, char *identifier);
} gs;

static int method, verbose, reported, attached_by_us;

static void *optional(const char *framework, const char *name)
{
    void *sym = find_sym(framework, name);
    if (verbose && !sym)
        printf("  symbol %s: missing\n", name);
    return sym;
}

int inj_keyboard(const char *name, int be_verbose)
{
    verbose = be_verbose;
    reported = 0;
    hid_key_sender_set = 0;
    if (!strcmp(name, "hid")) {
        method = METHOD_HID;
    } else if (!strcmp(name, "hid-sender0") || !strcmp(name, "hid-home")) {
        method = METHOD_HID;
        hid_key_sender = name[4] == 's' ? 0 : HOME_SENDER;
        hid_key_sender_set = 1;
    } else if (!strcmp(name, "hid-attached")) {
        method = METHOD_HID_ATTACHED;
        *(void **)&gs.attached = optional(FW_GS, "GSEventIsHardwareKeyboardAttached");
        *(void **)&gs.set_attached = optional(FW_GS, "GSEventSetHardwareKeyboardAttached");
        if (!gs.attached || !gs.set_attached)
            return 0;
        if (verbose)
            printf("  hardware keyboard attached now: %d\n", gs.attached());
    } else if (!strcmp(name, "gs")) {
        method = METHOD_GS;
        *(void **)&gs.send = optional(FW_GS, "GSSendEvent");
        *(void **)&gs.named_port = optional(FW_GS, "GSCopyPurpleNamedPort");
        *(void **)&gs.sbs_port = optional(FW_SBS, "SBSSpringBoardServerPort");
        *(void **)&gs.frontmost = optional(FW_SBS, "SBFrontmostApplicationDisplayIdentifier");
        if (!gs.named_port || !gs.send)
            return 0;
    } else {
        return 0;
    }
    return 1;
}

int inj_has_text(void)
{
    return method >= METHOD_GS;
}

void keyboard_prepare(void)
{
    if (method != METHOD_HID_ATTACHED || attached_by_us || gs.attached())
        return;
    gs.set_attached(1, 0);
    attached_by_us = 1;
    if (verbose)
        printf("  hardware keyboard set as attached, now reads %d\n", gs.attached());
    usleep(300 * 1000);      /* apps are told by a notification */
}

void inj_keyboard_idle(void)
{
    if (!attached_by_us)
        return;
    gs.set_attached(0, 0);
    attached_by_us = 0;
    if (verbose)
        puts("  hardware keyboard state restored");
}

/* The port of the frontmost application, or of SpringBoard if there is none. */
static mach_port_t target_port(void)
{
    char id[1024] = { 0 };
    mach_port_t server = gs.sbs_port ? gs.sbs_port() : MACH_PORT_NULL;
    if (server && gs.frontmost)
        gs.frontmost(server, id);
    id[sizeof id - 1] = 0;
    mach_port_t port = gs.named_port(id[0] ? id : "com.apple.springboard");
    if (verbose && !reported) {
        printf("  SpringBoardServices port: %s, frontmost app: %s\n",
               server ? "ok" : "none", id[0] ? id : "(none reported: home screen, or no access)");
        printf("  event port of %s: %s\n", id[0] ? id : "com.apple.springboard",
               port ? "ok" : "not found");
    }
    return port;
}

/* One UTF-16 unit. Only the key down: iOS 6 types the character again on a key up. */
static void send_unit(uint16_t c, mach_port_t port)
{
    struct key_event e;
    memset(&e, 0, sizeof e);
    e.type = GS_KEY_DOWN;
    e.timestamp = mach_absolute_time();
    e.info_size = KEY_INFO_SIZE;
    e.text.length = 1;
    e.text.chars[0] = c;
    e.unmodified = e.shifted = e.text;
    gs.send(&e, port);
    reported = 1;
}

void inj_text(uint32_t c)
{
    mach_port_t port = MACH_PORT_NULL;
    if (!(port = target_port())) {
        reported = 1;
        return;
    }
    if (c > 0xffff) {
        c -= 0x10000;
        send_unit(0xd800 + (c >> 10), port);
        send_unit(0xdc00 + (c & 0x3ff), port);
    } else {
        send_unit((uint16_t)c, port);
    }
    if (port)
        mach_port_deallocate(mach_task_self(), port);
}
