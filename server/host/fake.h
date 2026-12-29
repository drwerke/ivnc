/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared by the parts of the fake device of the PC tests. */
#ifndef IVNC_FAKE_H
#define IVNC_FAKE_H

#include <stddef.h>
#include <stdint.h>

void fake_note(const char *text);                /* into $IVNC_FAKE_LOG */
int fake_read(const char *path, uint32_t *pixels, size_t n);
int fake_screen(uint32_t *pixels, size_t n);     /* $IVNC_FAKE_SCREEN */

#endif
