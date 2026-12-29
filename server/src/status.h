/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The state file read by the settings panel:
 * "state=listening|connected|error port=N lan=0|1 message=CODE
 * codec=h264|tight|other|none pid=N" */
#ifndef IVNC_STATUS_H
#define IVNC_STATUS_H

/* folder holds the file "status"; NULL turns all of this off */
void status_init(const char *folder);
/* writes the file and posts the notification, only if something changed */
void status_set(const char *state, int port, int lan, const char *message);
/* the encoding in use; rewrites the file when it changes */
void status_codec(const char *codec);
/* For a signal handler, before giving up on a stuck capture: leaves the file
 * saying "error", "no-capture". Async-signal-safe. */
void status_stuck(void);
/* removes the file, unless it was left there to report an error */
void status_end(void);

#endif
