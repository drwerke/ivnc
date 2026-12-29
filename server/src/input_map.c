/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Translation of VNC pointer and key events into touches and HID keys.
 * Every press is remembered so that it can always be released. */
#include "input_map.h"
#include "backend.h"

#include <stddef.h>
#include <string.h>

enum {
    MOVE_MS = 16,          /* at most about 60 moves per second */
    TOUCH_MIN_MS = 40,     /* a click must not be a zero length touch */
    BUTTON_MIN_MS = 80,
    BUTTON_MAX_MS = 5000,  /* Home and lock are released even if the client is not */
    WHEEL_STEP = 40,       /* panel points per wheel notch */
    WHEEL_SPEED = 10,      /* panel points per animation step */
    WHEEL_REST_MS = 80,    /* finger stays still before lifting: less fling */
    PAGE_KEY = 0x07, PAGE_CONSUMER = 0x0c,
    USAGE_HOME = 0x40, USAGE_POWER = 0x30,
    KEY_LCTRL = 0xe0, KEY_LSHIFT = 0xe1, KEY_LALT = 0xe2, KEY_LGUI = 0xe3,
    KEY_RSHIFT = 0xe5,
    MAX_HELD = 32,
};

static struct {
    int width, height, points_w, points_h, idle_ms;
    int buttons;
    uint64_t last_input;

    /* left button */
    int touching, lifting, move_pending;
    float x, y;            /* last position sent */
    float px, py;          /* latest position received */
    uint64_t down_at, moved_at, lift_at;

    /* wheel gesture */
    int wheel;
    float wx, wy, tx, ty;
    uint64_t wheel_at, step_at;

    /* Home (0) and lock (1) */
    struct { int down, lifting; uint64_t down_at, lift_at; } button[2];

    int held[MAX_HELD];    /* keyboard usages currently down */
    int nheld;
} st;

static const int button_usage[2] = { USAGE_HOME, USAGE_POWER };

void input_init(int width, int height, int points_w, int points_h, int idle_release_ms)
{
    memset(&st, 0, sizeof st);
    st.width = width;
    st.height = height;
    st.points_w = points_w;
    st.points_h = points_h;
    st.idle_ms = idle_release_ms;
}

/* ---- keys ---- */

static int held_index(int usage)
{
    for (int i = 0; i < st.nheld; i++)
        if (st.held[i] == usage)
            return i;
    return -1;
}

static void press(int usage)
{
    if (held_index(usage) >= 0 || st.nheld == MAX_HELD)
        return;
    st.held[st.nheld++] = usage;
    inj_key(PAGE_KEY, usage, 1);
}

static void release(int usage)
{
    int i = held_index(usage);
    if (i < 0)
        return;
    st.held[i] = st.held[--st.nheld];
    inj_key(PAGE_KEY, usage, 0);
}

static void stroke(int usage)
{
    inj_key(PAGE_KEY, usage, 1);
    inj_key(PAGE_KEY, usage, 0);
}

/* US layout: printable ASCII to HID usage, with or without shift */
static int usage_for(uint32_t c, int *shift)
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
    if (c == ' ')
        return 0x2c;
    if (c < 0x21 || c > 0x7e)
        return 0;
    if ((p = strchr(digits, (int)c)))
        return *shift = 1, 0x1e + (int)(p - digits);
    if ((p = strchr(plain, (int)c)))
        return 0x2d + (int)(p - plain);
    if ((p = strchr(plain2, (int)c)))
        return 0x33 + (int)(p - plain2);
    if ((p = strchr(shifted, (int)c)))
        return *shift = 1, 0x2d + (int)(p - shifted);
    if ((p = strchr(shifted2, (int)c)))
        return *shift = 1, 0x33 + (int)(p - shifted2);
    return 0;
}

static int shortcut_held(void)
{
    return held_index(KEY_LCTRL) >= 0 || held_index(KEY_LALT) >= 0 ||
           held_index(KEY_LGUI) >= 0;
}

/* Press and release one character, forcing the shift state it needs and then
 * restoring the one the client holds. With Ctrl, Alt or Cmd held it is a
 * shortcut: the client's modifiers are left alone. */
static void type_char(uint32_t c)
{
    int need, usage = usage_for(c, &need);
    if (!usage)
        return;
    int left = held_index(KEY_LSHIFT) >= 0, right = held_index(KEY_RSHIFT) >= 0;
    if (shortcut_held() || need == (left || right)) {
        stroke(usage);
    } else if (need) {
        inj_key(PAGE_KEY, KEY_LSHIFT, 1);
        stroke(usage);
        inj_key(PAGE_KEY, KEY_LSHIFT, 0);
    } else {
        if (left)
            inj_key(PAGE_KEY, KEY_LSHIFT, 0);
        if (right)
            inj_key(PAGE_KEY, KEY_RSHIFT, 0);
        stroke(usage);
        if (left)
            inj_key(PAGE_KEY, KEY_LSHIFT, 1);
        if (right)
            inj_key(PAGE_KEY, KEY_RSHIFT, 1);
    }
}

/* Latin-1 letters typed as Option dead key + letter (US hardware keyboard).
 * Not verified on iOS 6. */
static void type_accented(uint32_t c)
{
    static const struct { char mark; const char *base; const char *latin1; } set[] = {
        { '`', "aeiouAEIOU", "\xe0\xe8\xec\xf2\xf9\xc0\xc8\xcc\xd2\xd9" },
        { 'e', "aeiouyAEIOUY", "\xe1\xe9\xed\xf3\xfa\xfd\xc1\xc9\xcd\xd3\xda\xdd" },
        { 'i', "aeiouAEIOU", "\xe2\xea\xee\xf4\xfb\xc2\xca\xce\xd4\xdb" },
        { 'u', "aeiouyAEIOU", "\xe4\xeb\xef\xf6\xfc\xff\xc4\xcb\xcf\xd6\xdc" },
        { 'n', "anoANO", "\xe3\xf1\xf5\xc3\xd1\xd5" },
    };
    if (c == 0xe7 || c == 0xc7) {              /* c cedilla: Option+c */
        press(KEY_LALT);
        type_char(c == 0xc7 ? 'C' : 'c');
        release(KEY_LALT);
        return;
    }
    for (size_t i = 0; i < sizeof set / sizeof *set; i++) {
        const char *p = strchr(set[i].latin1, (char)c);
        if (!p)
            continue;
        int was_alt = held_index(KEY_LALT) >= 0;
        press(KEY_LALT);
        stroke(set[i].mark == '`' ? 0x35 : 0x04 + set[i].mark - 'a');
        if (!was_alt)
            release(KEY_LALT);
        type_char((unsigned char)set[i].base[p - set[i].latin1]);
        return;
    }
}

/* keys that are held as long as the client holds them */
static int usage_for_special(uint32_t k)
{
    switch (k) {
    case 0xff0d: case 0xff8d: return 0x28;     /* Return, keypad Enter */
    case 0xff1b: return 0x29;                  /* Escape */
    case 0xff08: return 0x2a;                  /* BackSpace */
    case 0xff09: case 0xfe20: return 0x2b;     /* Tab */
    case 0xffff: return 0x4c;                  /* forward Delete */
    case 0xff53: return 0x4f;                  /* Right */
    case 0xff51: return 0x50;                  /* Left */
    case 0xff54: return 0x51;                  /* Down */
    case 0xff52: return 0x52;                  /* Up */
    case 0xffe1: return KEY_LSHIFT;
    case 0xffe2: return KEY_RSHIFT;
    case 0xffe3: case 0xffe4: return KEY_LCTRL;
    case 0xffe9: case 0xffea: return KEY_LALT;
    case 0xffe7: case 0xffe8: case 0xffeb: case 0xffec: return KEY_LGUI;
    default: return 0;
    }
}

/* the character a key stands for, or 0 for keys that stay HID usages */
static uint32_t text_for(uint32_t k, int unicode)
{
    if (unicode)
        return k <= 0x10ffff ? k : 0;
    if ((k >= 0x20 && k <= 0x7e) || (k >= 0xa0 && k <= 0xff) || k == 0x20ac)
        return k;
    if (k >= 0xffb0 && k <= 0xffb9)
        return '0' + (k - 0xffb0);
    return k == 0xff0d || k == 0xff8d ? '\r' : k == 0xff08 ? '\b' :
           k == 0xff09 ? '\t' : 0;
}

void input_key(int down, uint32_t keysym, uint64_t now)
{
    st.last_input = now;
    int unicode = (keysym & 0xff000000u) == 0x01000000u;
    if (unicode)
        keysym &= 0x00ffffffu;
    if (inj_has_text()) {
        uint32_t c = text_for(keysym, unicode);
        if (c && !shortcut_held()) {
            if (down)
                inj_text(c);
            return;
        }
    }
    int usage = usage_for_special(keysym);
    if (usage) {
        if (down)
            press(usage);
        else
            release(usage);
        return;
    }
    if (!down)
        return;                                  /* characters are typed on press */
    if (keysym >= 0xffb0 && keysym <= 0xffb9)    /* keypad digits */
        keysym = '0' + (keysym - 0xffb0);
    if (keysym >= 0x20 && keysym <= 0x7e)
        type_char(keysym);
    else if (keysym >= 0xc0 && keysym <= 0xff)
        type_accented(keysym);
}

/* ---- pointer ---- */

static float clampf(float v)
{
    return v < 0.02f ? 0.02f : v > 0.98f ? 0.98f : v;
}

static void flush_move(uint64_t now)
{
    if (!st.move_pending)
        return;
    st.x = st.px;
    st.y = st.py;
    st.move_pending = 0;
    st.moved_at = now;
    inj_touch(st.x, st.y, TOUCH_MOVE);
}

static void lift(void)
{
    if (!st.touching)
        return;
    st.touching = st.lifting = st.move_pending = 0;
    inj_touch(st.x, st.y, TOUCH_UP);
}

static void wheel_end(void)
{
    if (!st.wheel)
        return;
    st.wheel = 0;
    inj_touch(st.wx, st.wy, TOUCH_UP);
}

static void button_up(int i)
{
    if (!st.button[i].down)
        return;
    st.button[i].down = st.button[i].lifting = 0;
    inj_key(PAGE_CONSUMER, button_usage[i], 0);
}

static void button_change(int i, int down, uint64_t now)
{
    if (down) {
        button_up(i);
        st.button[i].down = 1;
        st.button[i].down_at = now;
        inj_key(PAGE_CONSUMER, button_usage[i], 1);
    } else if (st.button[i].down) {
        st.button[i].lifting = 1;
        st.button[i].lift_at = st.button[i].down_at + BUTTON_MIN_MS;
    }
}

/* dx, dy: direction in which the finger moves */
static void wheel_notch(int dx, int dy, uint64_t now)
{
    float sx = (float)WHEEL_STEP / st.points_w * dx, sy = (float)WHEEL_STEP / st.points_h * dy;
    if (st.touching) {
        if (!st.lifting)
            return;               /* a real drag wins over the wheel */
        lift();
    }
    if (!st.wheel) {
        st.wx = clampf(st.px);
        st.wy = clampf(st.py);
        /* too close to the edge it would move towards: start mid screen */
        if (dx && (st.wx + sx < 0.02f || st.wx + sx > 0.98f))
            st.wx = 0.5f;
        if (dy && (st.wy + sy < 0.02f || st.wy + sy > 0.98f))
            st.wy = 0.5f;
        st.tx = st.wx;
        st.ty = st.wy;
        st.wheel = 1;
        st.step_at = now;
        inj_touch(st.wx, st.wy, TOUCH_DOWN);
    }
    st.tx = clampf(st.tx + sx);
    st.ty = clampf(st.ty + sy);
    st.wheel_at = now;
}

void input_pointer(int buttons, int x, int y, uint64_t now)
{
    int changed = buttons ^ st.buttons;
    st.buttons = buttons;
    st.last_input = now;
    x = x < 0 ? 0 : x >= st.width ? st.width - 1 : x;
    y = y < 0 ? 0 : y >= st.height ? st.height - 1 : y;
    st.px = (x + 0.5f) / st.width;
    st.py = (y + 0.5f) / st.height;

    if (changed & 1) {
        if (buttons & 1) {
            wheel_end();
            lift();               /* a release still waiting */
            st.touching = 1;
            st.x = st.px;
            st.y = st.py;
            st.down_at = st.moved_at = now;
            inj_touch(st.x, st.y, TOUCH_DOWN);
        } else if (st.touching) {
            if (st.px != st.x || st.py != st.y)
                st.move_pending = 1;
            flush_move(now);
            st.lifting = 1;
            st.lift_at = st.down_at + TOUCH_MIN_MS;
        }
    } else if ((buttons & 1) && st.touching) {
        st.move_pending = st.px != st.x || st.py != st.y;
        if (now - st.moved_at >= MOVE_MS)
            flush_move(now);
    }
    if (changed & 2)
        button_change(1, buttons & 2, now);      /* middle: lock */
    if (changed & 4)
        button_change(0, buttons & 4, now);      /* right: Home */

    int wheel = changed & buttons;
    if (wheel & 8)
        wheel_notch(0, 1, now);                  /* wheel up: finger goes down */
    if (wheel & 16)
        wheel_notch(0, -1, now);
    if (wheel & 32)
        wheel_notch(1, 0, now);
    if (wheel & 64)
        wheel_notch(-1, 0, now);
    input_tick(now);
}

static void sooner(int *wait, uint64_t at, uint64_t now)
{
    int ms = at > now ? (int)(at - now) : 0;
    if (*wait < 0 || ms < *wait)
        *wait = ms;
}

static float toward(float v, float target, float step)
{
    if (target - v > step)
        return v + step;
    if (v - target > step)
        return v - step;
    return target;
}

int input_tick(uint64_t now)
{
    int wait = -1;

    int holding = st.touching || st.wheel || st.button[0].down ||
                  st.button[1].down || st.nheld;
    if (holding && now - st.last_input >= (uint64_t)st.idle_ms) {
        input_release_all();
        return -1;
    }

    if (st.move_pending) {
        if (now - st.moved_at >= MOVE_MS)
            flush_move(now);
        else
            sooner(&wait, st.moved_at + MOVE_MS, now);
    }
    if (st.lifting) {
        if (now >= st.lift_at)
            lift();
        else
            sooner(&wait, st.lift_at, now);
    }
    for (int i = 0; i < 2; i++) {
        if (!st.button[i].down)
            continue;
        uint64_t at = st.button[i].lifting ? st.button[i].lift_at
                                           : st.button[i].down_at + BUTTON_MAX_MS;
        if (now >= at)
            button_up(i);
        else
            sooner(&wait, at, now);
    }
    if (st.wheel) {
        if (st.wx != st.tx || st.wy != st.ty) {
            if (now - st.step_at >= MOVE_MS) {
                st.wx = toward(st.wx, st.tx, (float)WHEEL_SPEED / st.points_w);
                st.wy = toward(st.wy, st.ty, (float)WHEEL_SPEED / st.points_h);
                st.step_at = now;
                inj_touch(st.wx, st.wy, TOUCH_MOVE);
            }
            sooner(&wait, st.step_at + MOVE_MS, now);
        } else if (now - st.step_at >= WHEEL_REST_MS &&
                   now - st.wheel_at >= WHEEL_REST_MS) {
            wheel_end();
        } else {
            uint64_t last = st.step_at > st.wheel_at ? st.step_at : st.wheel_at;
            sooner(&wait, last + WHEEL_REST_MS, now);
        }
    }
    holding = st.touching || st.wheel || st.button[0].down ||
              st.button[1].down || st.nheld;
    if (holding)
        sooner(&wait, st.last_input + st.idle_ms, now);
    return wait;
}

void input_release_all(void)
{
    lift();
    wheel_end();
    button_up(0);
    button_up(1);
    while (st.nheld)
        release(st.held[st.nheld - 1]);
    st.buttons = 0;
}
