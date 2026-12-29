/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the server needs from the device: screen capture, input, clock.
 * Implemented by ios_backend.c, and by host/fake_backend.c for the PC tests. */
#ifndef IVNC_BACKEND_H
#define IVNC_BACKEND_H

#include <stddef.h>
#include <stdint.h>

enum { TOUCH_DOWN, TOUCH_MOVE, TOUCH_UP };

/* The size is that of the upright picture, in device pixels: a panel mounted
 * sideways is turned. No surface is created yet. */
int cap_init(int *width, int *height);
/* Frames are width * height pixels, or half of each with 'half', packed, bytes
 * in B,G,R,X order. */
int cap_open(int half);
int cap_frame(uint32_t *pixels);
/* can such frames go to the hardware encoder? */
int cap_video(int half);
void cap_close(void);                    /* frees the surface */

/* Hardware H.264 of the screen, without a copy in between. */
enum { CAP_RENDER, CAP_FB };
struct video_out {
    const unsigned char *data;
    size_t len;
    int key;
    uint32_t hash_us;
    int black;             /* CAP_FB: pure black pixels, in thousandths */
};
/* 0 if the encoder cannot be had now. The first frame of a session is a key
 * frame. Needs cap_open. */
int video_open(int width, int height, int bitrate, int fps);
/* out->hash_us, the time spent looking for a change, is set in every case.
 * CAP_RENDER encodes what the last cap_frame rendered. CAP_FB encodes what the
 * framebuffer shows, and returns 0 if it looks as the last time. A framebuffer
 * picture with more than max_black thousandths of black is not encoded; -1 for
 * max_black only looks.
 * 1: a frame in *out, Annex B; -1: the encoder failed; -2: no framebuffer;
 * -3: too black, out->black says how much. */
int video_frame(int source, int max_black, struct video_out *out);
void video_close(void);                  /* before cap_close */

/* x and y are fractions (0..1) of the upright picture: the portrait layout of
 * the digitizer */
int inj_init(void);
void inj_touch(float x, float y, int phase);
void inj_key(int page, int usage, int down);
void inj_close(void);

/* How keyboard input is delivered; see KEYBOARD_METHODS. Returns 0 if the
 * method is unknown or cannot be used. verbose prints what is being done. */
#define KEYBOARD_METHODS "hid|hid-sender0|hid-home|hid-attached|gs"
#define DEFAULT_KEYBOARD "gs"
int inj_keyboard(const char *method, int verbose);
int inj_has_text(void);              /* characters go through inj_text */
void inj_text(uint32_t codepoint);
void inj_keyboard_idle(void);        /* undoes temporary keyboard state */

/* Keeps the device from idle sleep (the display still turns off) until called
 * with 0. Only reports a failure. */
void power_hold(int on);

/* monotonic milliseconds; this clock stands still while the device sleeps */
uint64_t mono_ms(void);
uint64_t mono_us(void);                  /* the same clock, microseconds */

/* notifications shared with the settings panel */
void changes_watch(void);
int changes_pending(void);               /* settings or password changed */
void status_notify(void);                /* the status file changed */

#endif
