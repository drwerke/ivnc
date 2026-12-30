/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "core.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

const char *const ivnc_key_names[IVNC_KEYS] = {
    "Enabled", "Port", "FPS", "Scale", "ViewOnly", "AllowLAN", "Quality",
    "HardwareVideo", "Network"
};

static const char *const quality_names[] = { "fast", "balanced", "sharp" };
static const char *const network_names[] = { "auto", "fast", "slow" };

/* ---- preferences ---- */

struct ivnc_prefs ivnc_prefs_defaults(void)
{
    return (struct ivnc_prefs){ .port = IVNC_PORT_DEFAULT, .fps = IVNC_FPS_DEFAULT,
                                .quality = IVNC_BALANCED, .hardware = 1, .half = -1 };
}

static int whole(struct ivnc_value v, int min, int max, int fallback)
{
    if (v.kind != IVNC_NUMBER || !(v.number >= min && v.number <= max) ||
        v.number != (int)v.number)
        return fallback;
    return (int)v.number;
}

static int yes(struct ivnc_value v)
{
    return v.kind == IVNC_BOOL && v.number == 1;
}

struct ivnc_prefs ivnc_prefs_from_values(const struct ivnc_value v[IVNC_KEYS])
{
    struct ivnc_prefs p = ivnc_prefs_defaults();
    p.enabled = yes(v[IVNC_K_ENABLED]);
    p.port = whole(v[IVNC_K_PORT], IVNC_PORT_MIN, IVNC_PORT_MAX, p.port);
    p.fps = whole(v[IVNC_K_FPS], 1, IVNC_FPS_MAX, p.fps);
    /* as the server reads it: 1 or 0.5, anything else leaves the choice to it */
    if (v[IVNC_K_SCALE].kind == IVNC_NUMBER &&
        (v[IVNC_K_SCALE].number == 1 || v[IVNC_K_SCALE].number == 0.5))
        p.half = v[IVNC_K_SCALE].number == 0.5;
    /* a damaged ViewOnly must not give control of the device away */
    p.view_only = yes(v[IVNC_K_VIEW_ONLY]) ||
                  (v[IVNC_K_VIEW_ONLY].kind != IVNC_ABSENT &&
                   v[IVNC_K_VIEW_ONLY].kind != IVNC_BOOL);
    p.lan = yes(v[IVNC_K_ALLOW_LAN]);
    /* on unless said otherwise; a damaged value turns it off */
    p.hardware = v[IVNC_K_HARDWARE].kind == IVNC_ABSENT || yes(v[IVNC_K_HARDWARE]);
    if (v[IVNC_K_QUALITY].kind == IVNC_STRING && v[IVNC_K_QUALITY].string)
        for (int i = 0; i < 3; i++)
            if (!strcmp(v[IVNC_K_QUALITY].string, quality_names[i]))
                p.quality = (enum ivnc_quality)i;
    if (v[IVNC_K_NETWORK].kind == IVNC_STRING && v[IVNC_K_NETWORK].string)
        for (int i = 0; i < 3; i++)
            if (!strcmp(v[IVNC_K_NETWORK].string, network_names[i]))
                p.network = (enum ivnc_network)i;
    return p;
}

const char *ivnc_quality_name(enum ivnc_quality q)
{
    return quality_names[q >= IVNC_FAST && q <= IVNC_SHARP ? q : IVNC_BALANCED];
}

const char *ivnc_network_name(enum ivnc_network n)
{
    return network_names[n >= IVNC_NET_AUTO && n <= IVNC_NET_SLOW ? n : IVNC_NET_AUTO];
}

size_t ivnc_prefs_xml(const struct ivnc_prefs *p, char *out, size_t size)
{
#define B(x) ((x) ? "<true/>" : "<false/>")
    int n = snprintf(out, size,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n<dict>\n"
        "\t<key>Enabled</key>\n\t%s\n"
        "\t<key>Port</key>\n\t<integer>%d</integer>\n"
        "\t<key>FPS</key>\n\t<integer>%d</integer>\n"
        "%s"
        "\t<key>ViewOnly</key>\n\t%s\n"
        "\t<key>AllowLAN</key>\n\t%s\n"
        "\t<key>Quality</key>\n\t<string>%s</string>\n"
        "\t<key>HardwareVideo</key>\n\t%s\n"
        "\t<key>Network</key>\n\t<string>%s</string>\n"
        "</dict>\n</plist>\n",
        B(p->enabled), p->port, p->fps,
        p->half < 0 ? "" : p->half ? "\t<key>Scale</key>\n\t<real>0.5</real>\n"
                                   : "\t<key>Scale</key>\n\t<integer>1</integer>\n",
        B(p->view_only), B(p->lan), ivnc_quality_name(p->quality), B(p->hardware),
        ivnc_network_name(p->network));
#undef B
    return n > 0 && (size_t)n < size ? (size_t)n : 0;
}

/* ---- files ---- */

long ivnc_read_file(const char *path, char *out, size_t size)
{
    struct stat sb;
    size_t n = 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0 || !size)
        goto fail;
    if (fstat(fd, &sb) || !S_ISREG(sb.st_mode))
        goto fail;
    for (;;) {
        ssize_t r = read(fd, out + n, size - n);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            goto fail;
        if (r == 0)
            break;
        n += (size_t)r;
        if (n >= size)          /* no room for the NUL */
            goto fail;
    }
    close(fd);
    out[n] = 0;
    return (long)n;
fail:
    if (fd >= 0)
        close(fd);
    return -1;
}

static int write_all(int fd, const char *data, size_t size)
{
    while (size) {
        ssize_t w = write(fd, data, size);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return 0;
        data += w;
        size -= (size_t)w;
    }
    return 1;
}

int ivnc_write_atomic(const char *path, const void *data, size_t size, int mode)
{
    char tmp[1024];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= sizeof tmp)
        return 0;
    int fd = mkstemp(tmp);
    if (fd < 0)
        return 0;
    int ok = !fchmod(fd, (mode_t)mode) && write_all(fd, data, size) && !fsync(fd);
    ok = !close(fd) && ok;
    ok = ok && !rename(tmp, path);
    if (!ok)
        unlink(tmp);
    return ok;
}

int ivnc_touch_in_place(const char *path, int mode)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_NONBLOCK | O_NOFOLLOW, (mode_t)mode);
    if (fd < 0)
        return 0;
    struct stat sb;
    char line[32];
    int n = snprintf(line, sizeof line, "%ld\n", (long)time(NULL));
    int ok = !fstat(fd, &sb) && S_ISREG(sb.st_mode) && !ftruncate(fd, 0) &&
             write_all(fd, line, (size_t)n);
    return !close(fd) && ok;
}

int ivnc_file_present(const char *path)
{
    struct stat sb;
    return !stat(path, &sb) && S_ISREG(sb.st_mode) && sb.st_size > 0;
}

/* ---- status file ---- */

static int number_in(const char *text, size_t len, long max)
{
    long v = 0;
    if (!len)
        return -1;
    for (size_t i = 0; i < len; i++) {
        if (text[i] < '0' || text[i] > '9')
            return -1;
        v = v * 10 + (text[i] - '0');
        if (v > max)
            return -1;
    }
    return (int)v;
}

struct ivnc_status ivnc_status_parse(const char *text)
{
    static const char *const states[] = { "listening", "connected", "error" };
    struct ivnc_status s = { .state = IVNC_OFF };
    const char *p = text ? text : "";
    while (*p && *p != '\n' && *p != '\r') {
        size_t len = strcspn(p, " \t\r\n");
        const char *eq = memchr(p, '=', len);
        if (eq) {
            size_t key = (size_t)(eq - p), vl = len - key - 1;
            const char *v = eq + 1;
            if (key == 5 && !memcmp(p, "state", 5)) {
                s.state = IVNC_OFF;
                for (int i = 0; i < 3; i++)
                    if (strlen(states[i]) == vl && !memcmp(v, states[i], vl))
                        s.state = (enum ivnc_state)(IVNC_LISTENING + i);
            } else if (key == 4 && !memcmp(p, "port", 4)) {
                int port = number_in(v, vl, 65535);
                s.port = port > 0 ? port : 0;
            } else if (key == 3 && !memcmp(p, "pid", 3)) {
                int pid = number_in(v, vl, 99999999);
                s.pid = pid > 0 ? pid : 0;
            } else if (key == 5 && !memcmp(p, "codec", 5)) {
                s.codec = IVNC_CODEC_UNKNOWN;
                if (vl == 4 && !memcmp(v, "h264", 4))
                    s.codec = IVNC_CODEC_H264;
                else if (vl == 5 && (!memcmp(v, "tight", 5) || !memcmp(v, "other", 5)))
                    s.codec = IVNC_CODEC_SOFTWARE;
            } else if (key == 3 && !memcmp(p, "lan", 3)) {
                s.lan = vl == 1 && *v == '1';
            } else if (key == 7 && !memcmp(p, "message", 7)) {
                size_t n = 0;
                while (n < vl && n < sizeof s.message - 1 &&
                       strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-",
                              v[n]) && v[n])
                    n++;
                memcpy(s.message, v, n);
                s.message[n] = 0;
            }
        }
        p += len;
        p += strspn(p, " \t");
    }
    return s;
}

void ivnc_status_check(struct ivnc_status *s, int enabled)
{
    /* never 0 or negative: those name process groups. EPERM means alive */
    if (s->pid <= 0 || !kill((pid_t)s->pid, 0) || errno != ESRCH)
        return;
    if (!enabled) {
        s->state = IVNC_OFF;
    } else if (s->state != IVNC_ERROR) {
        s->state = IVNC_ERROR;
        s->stopped = 1;
        s->message[0] = 0;
    }
}

/* ---- input ---- */

int ivnc_parse_port(const char *text)
{
    int v = text ? number_in(text, strlen(text), IVNC_PORT_MAX) : -1;
    return v >= IVNC_PORT_MIN ? v : 0;
}

enum ivnc_pwcheck ivnc_password_check(const char *first, const char *second)
{
    for (const char *p = first; *p; p++)
        if (*p < 0x20 || *p > 0x7e)
            return IVNC_PW_CHARS;
    if (strlen(first) < IVNC_PASSWORD_MIN)
        return IVNC_PW_SHORT;
    if (strlen(first) > IVNC_PASSWORD_MAX)
        return IVNC_PW_LONG;
    return strcmp(first, second) ? IVNC_PW_MISMATCH : IVNC_PW_OK;
}

/* ---- ivncd passwd ---- */

/* a descriptor above 2, closed on exec */
static int above_std(int fd)
{
    int n = fcntl(fd, F_DUPFD, 3);
    close(fd);
    if (n >= 0)
        fcntl(n, F_SETFD, FD_CLOEXEC);
    return n;
}

/* 1 when the child has ended; counts the time spent sleeping */
static int wait_child(pid_t pid, int *status, int timeout_ms)
{
    for (int waited = 0;; waited += 10) {
        pid_t r = waitpid(pid, status, WNOHANG);
        if (r == pid)
            return 1;
        if (r < 0 && errno != EINTR) {
            *status = -1;       /* someone else collected it */
            return 1;
        }
        if (waited >= timeout_ms)
            return 0;
        nanosleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
    }
}

enum ivnc_pwresult ivnc_set_password(const char *program, const char *password, int timeout_ms)
{
    char line[IVNC_PASSWORD_MAX + 2];
    size_t len = strlen(password);
    if (len > IVNC_PASSWORD_MAX)
        return IVNC_FAILED;
    memcpy(line, password, len);
    line[len++] = '\n';

    /* a socket, so that a child which is already gone cannot raise SIGPIPE */
    int fd[2];
    enum ivnc_pwresult result = IVNC_FAILED;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fd))
        goto wipe;
    fd[0] = above_std(fd[0]);
    fd[1] = above_std(fd[1]);
    if (fd[0] < 0 || fd[1] < 0)
        goto close_both;
#ifdef SO_NOSIGPIPE
    if (setsockopt(fd[0], SOL_SOCKET, SO_NOSIGPIPE, &(int){ 1 }, sizeof(int)))
        goto close_both;
#endif

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&actions))
        goto close_both;
    if (posix_spawnattr_init(&attr)) {
        posix_spawn_file_actions_destroy(&actions);
        goto close_both;
    }
    posix_spawn_file_actions_adddup2(&actions, fd[1], 0);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    sigset_t none, defaults;
    sigemptyset(&none);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    sigaddset(&defaults, SIGCHLD);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGTERM);
    sigaddset(&defaults, SIGHUP);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    posix_spawnattr_setflags(&attr, flags);

    char *argv[] = { (char *)program, "passwd", "--stdin", NULL };
    char *envp[] = { "HOME=/var/mobile", "PATH=/usr/bin:/bin", NULL };
    pid_t pid;
    int err = posix_spawn(&pid, program, &actions, &attr, argv, envp);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    close(fd[1]);
    fd[1] = -1;
    if (err) {
        result = err == ENOENT || err == EACCES ? IVNC_MISSING : IVNC_FAILED;
        goto close_both;
    }

    /* one short line: it fits in the socket buffer, so this cannot block */
    int flag = 0;
#ifdef MSG_NOSIGNAL
    flag = MSG_NOSIGNAL;
#endif
    ssize_t sent = send(fd[0], line, len, flag);
    close(fd[0]);
    fd[0] = -1;

    int status;
    if (!wait_child(pid, &status, timeout_ms)) {
        kill(pid, SIGKILL);
        wait_child(pid, &status, 2000);
        result = IVNC_TIMEOUT;
    } else if (status != -1 && WIFEXITED(status)) {
        switch (WEXITSTATUS(status)) {
        case 0: result = sent == (ssize_t)len ? IVNC_SAVED : IVNC_FAILED; break;
        case 3: result = IVNC_REJECT_SHORT; break;
        case 4: result = IVNC_REJECT_CHARS; break;
        case 126:
        case 127: result = IVNC_MISSING; break;
        default: result = IVNC_FAILED;
        }
    }
close_both:
    if (fd[0] >= 0)
        close(fd[0]);
    if (fd[1] >= 0)
        close(fd[1]);
wipe:
    memset(line, 0, sizeof line);
    __asm__ volatile("" : : "r"(line) : "memory");   /* keep the wipe */
    return result;
}
