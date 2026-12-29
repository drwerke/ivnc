/* SPDX-License-Identifier: GPL-3.0-or-later */
/* H.264 settings that depend on the size of the picture. */
#include "video_params.h"

enum {
    MAX_WIDTH = 2048, MAX_HEIGHT = 1920,   /* 1536x2048 is refused by an A6X */
    BASE_PIXELS = 320 * 480,
    MAX_BITRATE = 16000000,
    MIN_ROOM = 512 * 1024,
};

int video_supports(int width, int height)
{
    return width > 0 && height > 0 && !(width & 1) && !(height & 1) &&
           width <= MAX_WIDTH && height <= MAX_HEIGHT;
}

/* The limits are those of the H.264 levels, in macroblocks per frame and per
 * second. iOS 6.1.3 knows Baseline 3.0, 3.1, 4.1 and AutoLevel only: with any
 * other name the encoder stays in the Main profile. */
const char *video_level(int width, int height, int fps)
{
    long frame = (long)((width + 15) / 16) * ((height + 15) / 16);
    long second = frame * fps;
    if (frame <= 1620 && second <= 40500)
        return "H264_Baseline_3_0";
    if (frame <= 3600 && second <= 108000)
        return "H264_Baseline_3_1";
    if (frame <= 8192 && second <= 245760)
        return "H264_Baseline_4_1";
    return "H264_Baseline_AutoLevel";
}

/* grows half as fast as the number of pixels */
int video_bitrate(int base, int width, int height)
{
    long long pixels = (long long)width * height;
    if (pixels <= BASE_PIXELS)
        return base;
    long long rate = base * (pixels + BASE_PIXELS) / (2 * BASE_PIXELS);
    return rate > MAX_BITRATE ? MAX_BITRATE : (int)rate;
}

size_t video_room(int width, int height)
{
    size_t pixels = (size_t)width * height;
    return pixels > MIN_ROOM ? pixels : MIN_ROOM;
}
