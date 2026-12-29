/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What the video encoder takes from the capture side. */
#ifndef IVNC_IOS_VIDEO_H
#define IVNC_IOS_VIDEO_H

#include "surface.h"

/* the surface the last cap_frame rendered into, or NULL */
SurfaceRef ios_render_surface(void);

#endif
