/* SPDX-License-Identifier: GPL-3.0-or-later */
/* H.264 settings that depend on the size of the picture. */
#ifndef IVNC_VIDEO_PARAMS_H
#define IVNC_VIDEO_PARAMS_H

#include <stddef.h>

/* can the hardware encoder take this size at all? */
int video_supports(int width, int height);
/* the ProfileLevel name for VideoToolbox */
const char *video_level(int width, int height, int fps);
/* 'base' is the bit rate chosen for 320x480 */
int video_bitrate(int base, int width, int height);
/* room for one encoded frame */
size_t video_room(int width, int height);

#endif
