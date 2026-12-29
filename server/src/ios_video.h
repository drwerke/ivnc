/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the video encoder takes from the capture side. */
#ifndef IVNC_IOS_VIDEO_H
#define IVNC_IOS_VIDEO_H

#include "surface.h"

/* the surface that holds what the last cap_frame returned, or NULL */
SurfaceRef ios_render_surface(void);
/* If frames are turned or scaled: returns 1 and the size of the panel. */
int ios_transformed(int *width, int *height);
/* turns or scales a surface of the panel's size into the one above, which is
 * returned; NULL if it cannot */
SurfaceRef ios_transform(SurfaceRef panel);

#endif
