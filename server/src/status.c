/* SPDX-License-Identifier: GPL-3.0-or-later */
/* State file of the server. It never holds anything secret. */
#include "status.h"
#include "backend.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char file[1024], last[128];
static int keep;
static const char *codec = "none", *state_now, *message_now;
static int port_now, lan_now;
/* prepared ahead: a signal handler cannot format anything */
static char stuck_line[sizeof last], stuck_tmp[sizeof file + 8];
static size_t stuck_len;

void status_init(const char *folder)
{
    last[0] = file[0] = 0;
    keep = 0;
    stuck_len = 0;
    if (folder && (size_t)snprintf(file, sizeof file, "%s/status", folder) >= sizeof file)
        file[0] = 0;
}

/* does the file belong to another server that is still running? */
static int taken(void)
{
    char text[160] = { 0 };
    int fd = open(file, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, text, sizeof text - 1);
    close(fd);
    const char *p = n > 0 ? strstr(text, " pid=") : NULL;
    long pid = p ? strtol(p + 5, NULL, 10) : 0;
    return pid > 0 && pid != getpid() && (!kill((pid_t)pid, 0) || errno == EPERM);
}

static int write_file(const char *line)
{
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.XXXXXX", file);
    int fd = mkstemp(tmp);
    if (fd < 0)
        return 0;
    size_t len = strlen(line);
    int ok = !fchmod(fd, 0600) && write(fd, line, len) == (ssize_t)len;
    ok = !close(fd) && ok;
    ok = ok && !rename(tmp, file);
    if (!ok)
        unlink(tmp);
    return ok;
}

void status_set(const char *state, int port, int lan, const char *message)
{
    char line[sizeof last];
    if (!file[0])
        return;
    state_now = state;
    message_now = message;
    port_now = port;
    lan_now = lan;
    int error = !strcmp(state, "error");
    /* a second server that cannot start must not hide the running one */
    if (error && taken())
        return;
    snprintf(line, sizeof line, "state=%s port=%d lan=%d message=%s codec=%s pid=%ld\n",
             state, port, lan, message, codec, (long)getpid());
    keep = error;
    int n = snprintf(stuck_line, sizeof stuck_line,
                     "state=error port=%d lan=%d message=no-capture codec=none pid=%ld\n",
                     port, lan, (long)getpid());
    snprintf(stuck_tmp, sizeof stuck_tmp, "%s.stuck", file);
    stuck_len = n > 0 && (size_t)n < sizeof stuck_line ? (size_t)n : 0;
    if (!strcmp(line, last) || !write_file(line))
        return;
    strcpy(last, line);
    status_notify();
}

void status_codec(const char *name)
{
    if (!strcmp(name, codec))
        return;
    codec = name;
    if (state_now)
        status_set(state_now, port_now, lan_now, message_now);
}

void status_stuck(void)
{
    if (!stuck_len)
        return;
    unlink(stuck_tmp);
    int fd = open(stuck_tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return;
    int ok = write(fd, stuck_line, stuck_len) == (ssize_t)stuck_len;
    ok = !close(fd) && ok;
    if (!ok || rename(stuck_tmp, file))
        unlink(stuck_tmp);
}

void status_end(void)
{
    if (!file[0] || keep || taken())
        return;
    if (!unlink(file))
        status_notify();
    last[0] = 0;
}
