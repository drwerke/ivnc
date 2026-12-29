/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The VNC password file: 8 bytes in the traditional vncpasswd format. That
 * format is obfuscation only, what protects the password is the file mode. */
#include "passwd.h"

#include "d3des.h"

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

static unsigned char fixed_key[8] = { 23, 82, 107, 6, 35, 78, 88, 7 };

int mobile_folder(char *out, size_t size)
{
    const char *folder = "/var/mobile/Library/ivnc";
    const char *home = getenv("HOME");
    struct passwd *pw = getpwuid(geteuid());
#ifdef IVNC_TEST
    if (getenv("IVNC_DIR"))
        return (size_t)snprintf(out, size, "%s", getenv("IVNC_DIR")) < size;
#endif
    if (!(pw && !strcmp(pw->pw_name, "mobile")) &&
        !(home && !strcmp(home, "/var/mobile")))
        return 0;
    return (size_t)snprintf(out, size, "%s", folder) < size;
}

int passwd_default_path(char *out, size_t size)
{
    char folder[1000];
    if (mobile_folder(folder, sizeof folder))
        return (size_t)snprintf(out, size, "%s/passwd", folder) < size;
    const char *home = getenv("HOME");
    if (!home || !*home) {
        struct passwd *pw = getpwuid(geteuid());
        home = pw ? pw->pw_dir : NULL;
    }
    if (!home || (size_t)snprintf(out, size, "%s/.ivncd.passwd", home) >= size) {
        fputs("no home folder: use --passwd-file\n", stderr);
        return 0;
    }
    return 1;
}

static volatile sig_atomic_t prompt_signal;

static void on_prompt_signal(int sig)
{
    prompt_signal = sig;
}

/* one line without the newline; longer input than the buffer is rejected */
static int read_line(int fd, char *out, size_t size)
{
    size_t n = 0;
    char c;
    for (;;) {
        ssize_t r = read(fd, &c, 1);
        if (r < 0 && errno == EINTR && !prompt_signal)
            continue;
        if (r < 0)
            return 0;
        if (r == 0 || c == '\n')
            break;
        if (n + 1 >= size)
            return 0;
        out[n++] = c;
    }
    out[n] = 0;
    return 1;
}

static int ask(char *first, char *second, size_t size, int from_stdin)
{
    if (from_stdin || !isatty(STDIN_FILENO))
        return read_line(STDIN_FILENO, first, size) && strcpy(second, first);

    struct termios old, quiet;
    struct sigaction sa, old_int, old_term, old_hup;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_prompt_signal;   /* so that echo is always restored */
    sigaction(SIGINT, &sa, &old_int);
    sigaction(SIGTERM, &sa, &old_term);
    sigaction(SIGHUP, &sa, &old_hup);
    int ok = !tcgetattr(STDIN_FILENO, &old);
    if (ok) {
        quiet = old;
        quiet.c_lflag &= ~(tcflag_t)ECHO;
        ok = !tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    }
    if (ok) {
        fputs("New password: ", stderr);
        ok = read_line(STDIN_FILENO, first, size);
        if (ok) {
            fputs("\nRepeat it: ", stderr);
            ok = read_line(STDIN_FILENO, second, size);
        }
        fputc('\n', stderr);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &old);
    }
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGTERM, &old_term, NULL);
    sigaction(SIGHUP, &old_hup, NULL);
    return ok && !prompt_signal;
}

static int store(const char *path, const char *password)
{
    unsigned char plain[8] = { 0 }, hidden[8];
    size_t len = strlen(password);
    memcpy(plain, password, len < 8 ? len : 8);
    rfbDesKey(fixed_key, EN0);
    rfbDes(plain, hidden);
    memset(plain, 0, sizeof plain);

    char tmp[1024];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= sizeof tmp)
        return 0;
    int fd = mkstemp(tmp);
    if (fd < 0)
        return 0;
    int ok = !fchmod(fd, 0600) && write(fd, hidden, 8) == 8 && !fsync(fd);
    ok = !close(fd) && ok;
    ok = ok && !rename(tmp, path);
    if (!ok)
        unlink(tmp);
    return ok;
}

/* the parent folder of the default file may be missing */
static void make_folder(const char *path)
{
    char folder[1024];
    const char *slash = strrchr(path, '/');
    if (!slash || slash == path || (size_t)(slash - path) >= sizeof folder)
        return;
    memcpy(folder, path, slash - path);
    folder[slash - path] = 0;
    mkdir(folder, 0700);
}

int passwd_set(const char *path, int from_stdin)
{
    char first[128], second[128];
    int rc = PASSWD_FAILED;
    if (!ask(first, second, sizeof first, from_stdin)) {
        fputs("no password read\n", stderr);
        goto out;
    }
    if (strcmp(first, second)) {
        fputs("the two passwords differ\n", stderr);
        goto out;
    }
    for (const char *p = first; *p; p++)
        if (*p < 0x20 || *p > 0x7e) {
            fputs("use printable ASCII characters only\n", stderr);
            rc = PASSWD_CHARS;
            goto out;
        }
    if (strlen(first) < 6) {
        fputs("too short: at least 6 characters\n", stderr);
        rc = PASSWD_SHORT;
        goto out;
    }
    if (strlen(first) > 8)
        fputs("warning: VNC authentication only uses the first 8 characters\n", stderr);
    make_folder(path);
    if (!store(path, first)) {
        fprintf(stderr, "cannot write %s: %s\n", path, strerror(errno));
        goto out;
    }
    fputs("password saved\n", stderr);
    rc = PASSWD_SAVED;
out:
    memset(first, 0, sizeof first);
    memset(second, 0, sizeof second);
    return rc;
}

int passwd_load(const char *path, char out[9])
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        fprintf(stderr, "no password file %s (%s): run 'ivncd passwd' first\n",
                path, strerror(errno));
        return 0;
    }
    struct stat sb;
    unsigned char hidden[8];
    const char *why = NULL;
    if (fstat(fd, &sb) || !S_ISREG(sb.st_mode))
        why = "not a regular file";
    else if (sb.st_uid != geteuid())
        why = "owned by another user";
    else if (sb.st_mode & 077)
        why = "readable or writable by others (chmod 600)";
    else if (sb.st_size != 8 || read(fd, hidden, 8) != 8)
        why = "not a VNC password file";
    close(fd);
    if (why) {
        fprintf(stderr, "refusing %s: %s\n", path, why);
        return 0;
    }
    rfbDesKey(fixed_key, DE1);
    rfbDes(hidden, (unsigned char *)out);
    out[8] = 0;
    if (strlen(out) < 6) {
        fprintf(stderr, "refusing %s: password shorter than 6 characters\n", path);
        return 0;
    }
    return 1;
}
