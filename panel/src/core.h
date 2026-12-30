/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The logic of the iVNC settings panel, in plain C so that it can be tested on a PC. */
#ifndef IVNC_CORE_H
#define IVNC_CORE_H

#include <stddef.h>

#define IVNC_NOTIFY_CHANGED "io.github.drwerke.ivnc/changed"
#define IVNC_NOTIFY_STATUS "io.github.drwerke.ivnc/status"

enum { IVNC_PORT_DEFAULT = 5900, IVNC_PORT_MIN = 1024, IVNC_PORT_MAX = 65535,
       IVNC_FPS_DEFAULT = 20, IVNC_FPS_MAX = 30,
       IVNC_PASSWORD_MIN = 6, IVNC_PASSWORD_USED = 8, IVNC_PASSWORD_MAX = 64 };

/* ---- preferences ---- */

enum ivnc_quality { IVNC_FAST, IVNC_BALANCED, IVNC_SHARP };
enum ivnc_network { IVNC_NET_AUTO, IVNC_NET_FAST, IVNC_NET_SLOW };

struct ivnc_prefs {
    int enabled, port, fps;
    int half;               /* image size: 1 half, 0 full, -1 automatic */
    int view_only, lan;
    enum ivnc_quality quality;
    int hardware;           /* H.264 encoder of the device */
    enum ivnc_network network;  /* updates in flight: see the server */
};

enum ivnc_key { IVNC_K_ENABLED, IVNC_K_PORT, IVNC_K_FPS, IVNC_K_SCALE,
                IVNC_K_VIEW_ONLY, IVNC_K_ALLOW_LAN, IVNC_K_QUALITY,
                IVNC_K_HARDWARE, IVNC_K_NETWORK, IVNC_KEYS };

extern const char *const ivnc_key_names[IVNC_KEYS];

enum ivnc_kind { IVNC_ABSENT, IVNC_BOOL, IVNC_NUMBER, IVNC_STRING, IVNC_OTHER };

/* one value as found in the property list */
struct ivnc_value {
    enum ivnc_kind kind;
    double number;          /* numbers and booleans */
    const char *string;     /* strings */
};

struct ivnc_prefs ivnc_prefs_defaults(void);
/* wrong types and values out of range take the safe choice */
struct ivnc_prefs ivnc_prefs_from_values(const struct ivnc_value v[IVNC_KEYS]);
const char *ivnc_quality_name(enum ivnc_quality q);
const char *ivnc_network_name(enum ivnc_network n);
/* XML property list, without "Scale" for the automatic size; returns its length, 0 if 'out' is too small */
size_t ivnc_prefs_xml(const struct ivnc_prefs *p, char *out, size_t size);

/* ---- files ---- */

/* Reads a whole regular file and adds a NUL. Returns the length, or -1 if the
 * file is missing, not regular, or does not fit. Never blocks on a FIFO. */
long ivnc_read_file(const char *path, char *out, size_t size);
/* temporary file in the same folder, fsync, rename; 0 on failure */
int ivnc_write_atomic(const char *path, const void *data, size_t size, int mode);
/* rewrites a file keeping its inode (for launchd's WatchPaths); 0 on failure */
int ivnc_touch_in_place(const char *path, int mode);
/* a regular, not empty file */
int ivnc_file_present(const char *path);

/* ---- status file ---- */

enum ivnc_state { IVNC_OFF, IVNC_LISTENING, IVNC_CONNECTED, IVNC_ERROR };

/* how the picture is being encoded; tight and other are done in software */
enum ivnc_codec { IVNC_CODEC_UNKNOWN, IVNC_CODEC_H264, IVNC_CODEC_SOFTWARE };

struct ivnc_status {
    enum ivnc_state state;
    int port;               /* 0 if not given */
    int lan;
    enum ivnc_codec codec;  /* unknown if absent, none or not understood */
    int pid;                /* 0 if not given or not valid */
    int stopped;            /* set by ivnc_status_check */
    char message[33];       /* code made of letters, digits, '_' and '-' */
};

/* anything that is not understood reads as off */
struct ivnc_status ivnc_status_parse(const char *text);

/* If the process named by 'pid' does not exist the file is stale: off, or an
 * error (with 'stopped' set) when the server is meant to run. An error it had
 * reported keeps its code. Reused process numbers are accepted. */
void ivnc_status_check(struct ivnc_status *s, int enabled);

/* ---- input ---- */

/* digits only, IVNC_PORT_MIN..IVNC_PORT_MAX; returns 0 if invalid */
int ivnc_parse_port(const char *text);

enum ivnc_pwcheck { IVNC_PW_OK, IVNC_PW_MISMATCH, IVNC_PW_SHORT, IVNC_PW_LONG, IVNC_PW_CHARS };

enum ivnc_pwcheck ivnc_password_check(const char *first, const char *second);

/* ---- ivncd passwd ---- */

enum ivnc_pwresult { IVNC_SAVED, IVNC_REJECT_SHORT, IVNC_REJECT_CHARS, IVNC_FAILED,
                     IVNC_MISSING, IVNC_TIMEOUT };

/* Runs "program passwd --stdin", writes the password on its standard input and
 * waits at most timeout_ms. Blocks: not for the main thread. */
enum ivnc_pwresult ivnc_set_password(const char *program, const char *password, int timeout_ms);

#endif
