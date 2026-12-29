/* SPDX-License-Identifier: GPL-3.0-or-later */
/* IOHIDEvent injection, shared by the probe and the server. */
#include "hid.h"

#include <mach/mach_time.h>
#include <unistd.h>

struct hid_api hid;
uint64_t hid_sender, hid_key_sender;
int hid_key_sender_set;
int hid_dry_run;
static ClientRef client;

int hid_load(void)
{
#define H(field, name) if (!(hid.field = load_sym(FW_IOKIT, name))) return 0
    H(ClientCreate, "IOHIDEventSystemClientCreate");
    H(Dispatch, "IOHIDEventSystemClientDispatchEvent");
    H(Digitizer, "IOHIDEventCreateDigitizerEvent");
    H(Finger, "IOHIDEventCreateDigitizerFingerEvent");
    H(Keyboard, "IOHIDEventCreateKeyboardEvent");
    H(Append, "IOHIDEventAppendEvent");
    H(SetInteger, "IOHIDEventSetIntegerValue");
    H(SetSender, "IOHIDEventSetSenderID");
#undef H
    if (!hid_dry_run && !client) {
        client = hid.ClientCreate(kCFAllocatorDefault);
        if (!client) {
            fputs("IOHIDEventSystemClientCreate failed\n", stderr);
            return 0;
        }
    }
    return 1;
}

void hid_close(void)
{
    if (client) {
        usleep(200 * 1000);   /* dispatch is asynchronous */
        CFRelease(client);
        client = NULL;
    }
}

void hid_print_event(EventRef e)
{
    CFStringRef d = CFCopyDescription(e);
    char buf[4096];
    if (d && CFStringGetCString(d, buf, sizeof buf, kCFStringEncodingUTF8))
        puts(buf);
    else
        puts("(no description)");
    if (d)
        CFRelease(d);
}

static int send_event(EventRef e, uint64_t sender)
{
    if (!e) {
        fputs("event creation failed\n", stderr);
        return 0;
    }
    if (sender)
        hid.SetSender(e, sender);
    if (hid_dry_run)
        hid_print_event(e);
    else
        hid.Dispatch(client, e);
    CFRelease(e);
    return 1;
}

/* One finger inside a hand event, as the multitouch driver reports it. */
int hid_touch(float x, float y, int down, uint32_t mask)
{
    uint64_t t = mach_absolute_time();
    uint32_t parent_mask = mask & MASK_POSITION ? MASK_POSITION : MASK_TOUCH | MASK_IDENTITY;
    EventRef hand = hid.Digitizer(kCFAllocatorDefault, t, TRANSDUCER_HAND, 0, 0,
                                  parent_mask, 0, x, y, 0, 0, 0, 0, down, 0);
    EventRef finger = hid.Finger(kCFAllocatorDefault, t, 1, 2, mask, x, y, 0, 0, 0,
                                 down, down, 0);
    if (!hand || !finger) {
        if (hand)
            CFRelease(hand);
        if (finger)
            CFRelease(finger);
        fputs("digitizer event creation failed\n", stderr);
        return 0;
    }
    hid.SetInteger(hand, FIELD_DIGITIZER_DISPLAY_INTEGRATED, 1);
    hid.Append(hand, finger);
    CFRelease(finger);
    return send_event(hand, hid_sender);
}

int hid_key(uint16_t page, uint16_t usage, int down)
{
    uint64_t sender = page == PAGE_KEYBOARD && hid_key_sender_set ? hid_key_sender
                                                                : hid_sender;
    return send_event(hid.Keyboard(kCFAllocatorDefault, mach_absolute_time(),
                                   page, usage, down, 0), sender);
}
