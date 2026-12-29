/* SPDX-License-Identifier: GPL-3.0-or-later */
/* IOHIDEvent injection. */
#ifndef IVNC_HID_H
#define IVNC_HID_H

#include "common.h"

/* Minimal declarations. Types, fields and masks follow Apple's published
 * IOHIDFamily (the iOS 6 era one). Signatures are not stable across releases:
 * the digitizer creators and IOHIDEventSystemClientCreate differ in later
 * systems, so treat them as armv7/iOS 6 only. IOHIDFloat is float on 32 bit. */
typedef float HIDFloat;
typedef struct __IOHIDEvent *EventRef;
typedef struct __IOHIDEventSystemClient *ClientRef;
typedef void (*EventCallback)(void *target, void *refcon, void *sender, EventRef event);

enum {
    TRANSDUCER_HAND = 0x23,   /* 3 in current headers, 0x23 in the old ones */
    MASK_RANGE = 0x01, MASK_TOUCH = 0x02, MASK_POSITION = 0x04, MASK_IDENTITY = 0x20,
    TYPE_KEYBOARD = 3, TYPE_DIGITIZER = 11,
    FIELD_DIGITIZER_DISPLAY_INTEGRATED = (TYPE_DIGITIZER << 16) + 25,
    PAGE_KEYBOARD = 0x07, PAGE_CONSUMER = 0x0c,
    USAGE_MENU = 0x40, USAGE_POWER = 0x30, USAGE_LEFT_SHIFT = 0xe1,
};

/* value taken from later systems; drag and Home work with it on iOS 6 */
#define HID_DEFAULT_SENDER 0x8000000817319372ULL

struct hid_api {
    ClientRef (*ClientCreate)(CFAllocatorRef);
    void (*Dispatch)(ClientRef, EventRef);
    EventRef (*Digitizer)(CFAllocatorRef, uint64_t, uint32_t type, uint32_t index,
                          uint32_t identity, uint32_t mask, uint32_t buttons,
                          HIDFloat x, HIDFloat y, HIDFloat z, HIDFloat pressure,
                          HIDFloat barrel, Boolean range, Boolean touch, uint32_t options);
    EventRef (*Finger)(CFAllocatorRef, uint64_t, uint32_t index, uint32_t identity,
                       uint32_t mask, HIDFloat x, HIDFloat y, HIDFloat z, HIDFloat pressure,
                       HIDFloat twist, Boolean range, Boolean touch, uint32_t options);
    EventRef (*Keyboard)(CFAllocatorRef, uint64_t, uint16_t page, uint16_t usage,
                         Boolean down, uint32_t options);
    void (*Append)(EventRef, EventRef);
    void (*SetInteger)(EventRef, uint32_t field, int value);
    void (*SetSender)(EventRef, uint64_t);
};
extern struct hid_api hid;

/* sender 0 leaves the field unset; a dry run prints events instead of sending */
extern uint64_t hid_sender;
/* keyboard page events use this sender instead when hid_key_sender_set */
extern uint64_t hid_key_sender;
extern int hid_key_sender_set;
extern int hid_dry_run;

/* Everything needed for a release is loaded before the first press. */
int hid_load(void);
void hid_close(void);
void hid_print_event(EventRef e);
int hid_touch(float x, float y, int down, uint32_t mask);
int hid_key(uint16_t page, uint16_t usage, int down);

#endif
