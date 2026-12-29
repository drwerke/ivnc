/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the server needs from the device: screen capture, input, clock.
 * Implemented by ios_backend.c, and by host/fake_backend.c for the PC tests. */
#ifndef IVNC_BACKEND_H
#define IVNC_BACKEND_H

#include <stddef.h>
#include <stdint.h>

enum { TOUCH_DOWN, TOUCH_MOVE, TOUCH_UP };

/* Frames are width * height pixels, packed, bytes in B,G,R,X order. */
int cap_init(int *width, int *height);   /* no surface is created yet */
int cap_open(void);
int cap_frame(uint32_t *pixels);
void cap_close(void);                    /* frees the surface */

/* Hardware H.264 of the screen, without a copy in between. */
enum { CAP_RENDER, CAP_FB };
struct video_out { const unsigned char *data; size_t len; int key; uint32_t hash_us; };
/* 0 if the encoder cannot be had now. The first frame of a session is a key
 * frame. Needs cap_open. */
int video_open(int width, int height, int bitrate, int fps);
/* out->hash_us, the time spent looking for a change, is set in every case.
 * CAP_RENDER encodes what the last cap_frame rendered. CAP_FB encodes what the
 * framebuffer shows, and returns 0 if it looks as the last time.
 * 1: a frame in *out, Annex B; -1: the encoder failed; -2: no framebuffer. */
int video_frame(int source, struct video_out *out);
void video_close(void);                  /* before cap_close */

/* x and y are fractions (0..1) of the panel in its native portrait layout */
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

uint64_t mono_ms(void);                  /* monotonic milliseconds */
uint64_t mono_us(void);                  /* the same clock, microseconds */

/* notifications shared with the settings panel */
void changes_watch(void);
int changes_pending(void);               /* settings or password changed */
void status_notify(void);                /* the status file changed */

#endif
