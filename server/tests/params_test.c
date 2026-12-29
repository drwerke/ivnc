/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The H.264 level, bit rate and size limits by picture size. */
#include "video_params.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)
#define LEVEL(w, h, fps, name) CHECK(!strcmp(video_level(w, h, fps), "H264_Baseline_" name))

int main(void)
{
    LEVEL(320, 480, 20, "3_0");          /* the 3GS stays as it was */
    LEVEL(320, 480, 30, "3_0");
    LEVEL(160, 240, 20, "3_0");
    LEVEL(720, 576, 25, "3_0");          /* 1620 macroblocks, 40500 a second */
    LEVEL(720, 576, 26, "3_1");
    LEVEL(640, 960, 20, "3_1");
    LEVEL(768, 1024, 20, "3_1");         /* half an iPad 4 */
    LEVEL(1024, 768, 30, "3_1");
    LEVEL(1280, 720, 30, "3_1");
    LEVEL(1280, 736, 30, "4_1");
    LEVEL(1088, 1920, 30, "4_1");
    LEVEL(2048, 1536, 20, "AutoLevel");  /* 12288 macroblocks */

    CHECK(video_supports(320, 480));
    CHECK(video_supports(768, 1024));
    CHECK(video_supports(2048, 1536));
    CHECK(video_supports(1088, 1920));
    CHECK(!video_supports(1536, 2048));  /* too tall for the encoder */
    CHECK(!video_supports(321, 480));
    CHECK(!video_supports(320, 0));

    CHECK(video_bitrate(1000000, 320, 480) == 1000000);
    CHECK(video_bitrate(2000000, 320, 480) == 2000000);
    CHECK(video_bitrate(4000000, 320, 480) == 4000000);
    CHECK(video_bitrate(2000000, 160, 240) == 2000000);
    CHECK(video_bitrate(2000000, 768, 1024) == 6120000);
    CHECK(video_bitrate(4000000, 768, 1024) == 12240000);
    CHECK(video_bitrate(4000000, 2048, 1536) == 16000000);

    CHECK(video_room(320, 480) == 512 * 1024);
    CHECK(video_room(768, 1024) == 768 * 1024);

    printf("video parameters: %d failures\n", failures);
    return failures != 0;
}
