/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Input injection through the IOHIDEvent system, GraphicsServices for buttons. */
#include "common.h"
#include "hid.h"

#include <mach/mach_time.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t interrupted;

static void on_signal(int sig)
{
    interrupted = sig;
}

/* Signals only set a flag: the loops stop and still send every release. */
static void catch_signals(void)
{
    static const int sigs[] = { SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGALRM };
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    for (size_t i = 0; i < sizeof sigs / sizeof *sigs; i++)
        sigaction(sigs[i], &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

static void pause_ms(int ms)
{
    while (ms > 0 && !interrupted) {
        usleep((ms < 10 ? ms : 10) * 1000);
        ms -= 10;
    }
}

static int start_hid(const struct options *o)
{
    hid_sender = o->sender;
    hid_dry_run = o->dry_run;
    return hid_load();
}

static int gesture(const struct options *o, float x1, float y1, float x2, float y2,
                   int ms, int moves)
{
    if (o->use_gs) {
        fputs("--gs supports only 'button': touches would need the target app's "
              "event port and window context\n", stderr);
        return EXIT_USAGE;
    }
    catch_signals();
    if (!start_hid(o))
        return EXIT_MISSING;
    if (!hid_touch(x1, y1, 1, MASK_RANGE | MASK_TOUCH)) {
        hid_touch(x1, y1, 0, MASK_RANGE | MASK_TOUCH);
        hid_close();
        return EXIT_FAIL;
    }
    float x = x1, y = y1;
    uint64_t start = now_ticks();
    while (moves && !interrupted) {
        double f = ticks_ms(now_ticks() - start) / ms;
        if (f > 1)
            f = 1;
        x = x1 + (x2 - x1) * f;
        y = y1 + (y2 - y1) * f;
        if (!hid_touch(x, y, 1, MASK_POSITION) || f >= 1)
            break;
        pause_ms(16);
    }
    if (!moves)
        pause_ms(ms);
    int ok = hid_touch(x, y, 0, MASK_RANGE | MASK_TOUCH);   /* always lift */
    hid_close();
    if (interrupted)
        fputs("interrupted, finger lifted\n", stderr);
    else if (ok)
        puts(o->dry_run ? "dry run: nothing sent" : "sent (check the screen)");
    return ok && !interrupted ? EXIT_OK : EXIT_FAIL;
}

int cmd_tap(const struct options *o, float x, float y)
{
    return gesture(o, x, y, x, y, o->hold_ms, 0);
}

int cmd_drag(const struct options *o, float x1, float y1, float x2, float y2, int ms)
{
    return gesture(o, x1, y1, x2, y2, ms, 1);
}

/* GSEventRecord as documented by the class-dump era headers (32 bit). */
struct gs_record {
    int type, subtype;
    float x, y, window_x, window_y;
    int context_id;
    uint64_t timestamp;
    void *window;
    int flags;
    unsigned sender_pid;
    CFIndex info_size;
} __attribute__((packed, aligned(4)));

static int gs_button(const struct options *o, int home)
{
    void (*send)(const struct gs_record *) = load_sym(FW_GS, "GSSendSystemEvent");
    if (!send)
        return EXIT_MISSING;
    struct gs_record r;
    memset(&r, 0, sizeof r);
    r.type = home ? 1000 : 1010;   /* menu / lock button down */
    r.timestamp = mach_absolute_time();
    if (o->dry_run) {
        printf("dry run: GSEvent type %d then %d, record %zu bytes\n",
               r.type, r.type + 1, sizeof r);
        return EXIT_OK;
    }
    send(&r);
    pause_ms(o->hold_ms);
    r.type++;                      /* up: always sent */
    r.timestamp = mach_absolute_time();
    send(&r);
    usleep(200 * 1000);
    puts("sent with GraphicsServices (check the screen)");
    return interrupted ? EXIT_FAIL : EXIT_OK;
}

int cmd_button(const struct options *o, const char *which)
{
    int home = !strcmp(which, "home");
    uint16_t usage = home ? USAGE_MENU : USAGE_POWER;
    catch_signals();
    if (o->use_gs)
        return gs_button(o, home);
    if (!start_hid(o))
        return EXIT_MISSING;
    int ok = hid_key(PAGE_CONSUMER, usage, 1);
    pause_ms(o->hold_ms);
    ok = hid_key(PAGE_CONSUMER, usage, 0) && ok;
    hid_close();
    if (ok && !interrupted)
        puts(o->dry_run ? "dry run: nothing sent" : "sent (check the device)");
    return ok && !interrupted ? EXIT_OK : EXIT_FAIL;
}

/* US keyboard layout: ASCII to HID usage, with or without shift. */
static int usage_for(int c, int *shift)
{
    static const char plain[] = "-=[]\\", plain2[] = ";'`,./";
    static const char shifted[] = "_+{}|", shifted2[] = ":\"~<>?";
    static const char digits[] = "!@#$%^&*()";
    const char *p;
    *shift = 0;
    if (c >= 'a' && c <= 'z')
        return 0x04 + c - 'a';
    if (c >= 'A' && c <= 'Z')
        return *shift = 1, 0x04 + c - 'A';
    if (c >= '1' && c <= '9')
        return 0x1e + c - '1';
    if (c == '0')
        return 0x27;
    if (c == '\n' || c == '\r')
        return 0x28;
    if (c == 27)
        return 0x29;
    if (c == 8 || c == 127)
        return 0x2a;
    if (c == '\t')
        return 0x2b;
    if (c == ' ')
        return 0x2c;
    if (!c || c > 126)
        return 0;
    if ((p = strchr(digits, c)))
        return *shift = 1, 0x1e + (int)(p - digits);
    if ((p = strchr(plain, c)))
        return 0x2d + (int)(p - plain);
    if ((p = strchr(plain2, c)))
        return 0x33 + (int)(p - plain2);
    if ((p = strchr(shifted, c)))
        return *shift = 1, 0x2d + (int)(p - shifted);
    if ((p = strchr(shifted2, c)))
        return *shift = 1, 0x33 + (int)(p - shifted2);
    return 0;
}

int cmd_key(const struct options *o, int ch)
{
    int shift, usage = usage_for(ch, &shift);
    if (!usage || o->use_gs) {
        fputs(o->use_gs ? "--gs supports only 'button'\n"
                        : "character not supported\n", stderr);
        return EXIT_USAGE;
    }
    catch_signals();
    if (!start_hid(o))
        return EXIT_MISSING;
    int ok = 1;
    if (shift)
        ok = hid_key(PAGE_KEYBOARD, USAGE_LEFT_SHIFT, 1);
    ok = hid_key(PAGE_KEYBOARD, usage, 1) && ok;
    pause_ms(30);
    ok = hid_key(PAGE_KEYBOARD, usage, 0) && ok;
    if (shift)
        ok = hid_key(PAGE_KEYBOARD, USAGE_LEFT_SHIFT, 0) && ok;
    hid_close();
    if (ok && !interrupted)
        puts(o->dry_run ? "dry run: nothing sent" : "sent (check the focused field)");
    return ok && !interrupted ? EXIT_OK : EXIT_FAIL;
}

/* ---- listen: learn what real events look like on this system ---- */

static int (*get_type)(EventRef);
static uint64_t (*get_sender)(EventRef);
static int seen;

static void on_event(void *target, void *refcon, void *sender, EventRef event)
{
    (void)target; (void)refcon; (void)sender;
    int type = get_type(event);
    if (type != TYPE_DIGITIZER && type != TYPE_KEYBOARD)
        return;
    if (seen++ >= 40)
        return;
    printf("event type=%d senderID=0x%llx\n", type,
           (unsigned long long)get_sender(event));
    hid_print_event(event);
}

int cmd_listen(const struct options *o, double seconds)
{
    (void)o;
    ClientRef (*create)(CFAllocatorRef) =
        load_sym(FW_IOKIT, "IOHIDEventSystemClientCreate");
    void (*reg)(ClientRef, EventCallback, void *, void *) =
        load_sym(FW_IOKIT, "IOHIDEventSystemClientRegisterEventCallback");
    void (*sched)(ClientRef, CFRunLoopRef, CFStringRef) =
        load_sym(FW_IOKIT, "IOHIDEventSystemClientScheduleWithRunLoop");
    void (*unsched)(ClientRef, CFRunLoopRef, CFStringRef) =
        load_sym(FW_IOKIT, "IOHIDEventSystemClientUnscheduleWithRunLoop");
    get_type = load_sym(FW_IOKIT, "IOHIDEventGetType");
    get_sender = load_sym(FW_IOKIT, "IOHIDEventGetSenderID");
    if (!create || !reg || !sched || !get_type || !get_sender)
        return EXIT_MISSING;

    ClientRef c = create(kCFAllocatorDefault);
    if (!c) {
        fputs("IOHIDEventSystemClientCreate failed\n", stderr);
        return EXIT_FAIL;
    }
    reg(c, on_event, NULL, NULL);
    sched(c, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    printf("listening for %.1f s: touch the screen or press a button\n", seconds);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
    if (unsched)
        unsched(c, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    CFRelease(c);
    printf("%d digitizer/keyboard events%s\n", seen,
           seen ? "" : " (none: nothing touched, or monitoring not allowed)");
    return EXIT_OK;
}
