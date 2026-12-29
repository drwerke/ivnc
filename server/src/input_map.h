/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Translation of VNC pointer and key events into touches and HID keys. */
#ifndef IVNC_INPUT_MAP_H
#define IVNC_INPUT_MAP_H

#include <stdint.h>

/* width and height of the framebuffer the client sees; points_w and points_h of
 * the screen in points, which the wheel moves by */
void input_init(int width, int height, int points_w, int points_h, int idle_release_ms);
void input_pointer(int buttons, int x, int y, uint64_t now);
void input_key(int down, uint32_t keysym, uint64_t now);
/* sends what is due; returns the milliseconds until the next call is needed,
 * or -1 if nothing is pending */
int input_tick(uint64_t now);
void input_release_all(void);

#endif
