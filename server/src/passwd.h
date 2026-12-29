/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The VNC password file. */
#ifndef IVNC_PASSWD_H
#define IVNC_PASSWD_H

#include <stddef.h>

/* "/var/mobile/Library/ivnc" when the server runs for mobile, else 0 */
int mobile_folder(char *out, size_t size);
int passwd_default_path(char *out, size_t size);

enum { PASSWD_SAVED = 0, PASSWD_FAILED = 1, PASSWD_SHORT = 3, PASSWD_CHARS = 4 };
/* asks on the terminal (no echo) or, if from_stdin or there is no terminal,
 * reads one line from stdin; returns one of the codes above */
int passwd_set(const char *path, int from_stdin);
/* refuses files that are not private regular files of the current user */
int passwd_load(const char *path, char out[9]);

#endif
