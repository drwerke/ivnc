/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC tests of the panel logic. usage: test_core <group> <work folder> [fake ivncd] */
#include "core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failed = 1; } } while (0)

static char dir[512], path[600];

static const char *in_dir(const char *name)
{
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return path;
}

static struct ivnc_prefs one(int key, enum ivnc_kind kind, double number, const char *string)
{
    struct ivnc_value v[IVNC_KEYS] = { { IVNC_ABSENT, 0, NULL } };
    v[key] = (struct ivnc_value){ kind, number, string };
    return ivnc_prefs_from_values(v);
}

static void prefs(void)
{
    struct ivnc_value none[IVNC_KEYS] = { { IVNC_ABSENT, 0, NULL } };
    struct ivnc_prefs p = ivnc_prefs_from_values(none);
    CHECK(!p.enabled && p.port == 5900 && p.fps == 20 && p.half == -1 && !p.view_only &&
          !p.lan && p.quality == IVNC_BALANCED && p.hardware &&
          p.network == IVNC_NET_AUTO);
    CHECK(one(IVNC_K_ENABLED, IVNC_BOOL, 1, NULL).enabled);
    CHECK(!one(IVNC_K_ENABLED, IVNC_NUMBER, 1, NULL).enabled);
    CHECK(!one(IVNC_K_ALLOW_LAN, IVNC_STRING, 0, "YES").lan);
    CHECK(one(IVNC_K_VIEW_ONLY, IVNC_STRING, 0, "NO").view_only);
    CHECK(!one(IVNC_K_VIEW_ONLY, IVNC_BOOL, 0, NULL).view_only);
    CHECK(one(IVNC_K_PORT, IVNC_NUMBER, 6000, NULL).port == 6000);
    CHECK(one(IVNC_K_PORT, IVNC_NUMBER, 80, NULL).port == 5900);
    CHECK(one(IVNC_K_PORT, IVNC_NUMBER, 1e30, NULL).port == 5900);
    CHECK(one(IVNC_K_PORT, IVNC_STRING, 0, "6000").port == 5900);
    CHECK(one(IVNC_K_FPS, IVNC_NUMBER, 30, NULL).fps == 30);
    CHECK(one(IVNC_K_FPS, IVNC_NUMBER, 15, NULL).fps == 15);
    CHECK(one(IVNC_K_FPS, IVNC_NUMBER, 31, NULL).fps == 20);
    CHECK(one(IVNC_K_FPS, IVNC_NUMBER, 2.5, NULL).fps == 20);
    CHECK(one(IVNC_K_HARDWARE, IVNC_BOOL, 1, NULL).hardware);
    CHECK(!one(IVNC_K_HARDWARE, IVNC_BOOL, 0, NULL).hardware);
    CHECK(!one(IVNC_K_HARDWARE, IVNC_NUMBER, 1, NULL).hardware);
    CHECK(!one(IVNC_K_HARDWARE, IVNC_STRING, 0, "YES").hardware);
    CHECK(one(IVNC_K_SCALE, IVNC_NUMBER, 0.5, NULL).half == 1);
    CHECK(one(IVNC_K_SCALE, IVNC_NUMBER, 1, NULL).half == 0);
    CHECK(one(IVNC_K_SCALE, IVNC_NUMBER, 2, NULL).half == -1);
    CHECK(one(IVNC_K_SCALE, IVNC_STRING, 0, "0.5").half == -1);
    CHECK(one(IVNC_K_SCALE, IVNC_BOOL, 1, NULL).half == -1);
    CHECK(one(IVNC_K_QUALITY, IVNC_STRING, 0, "sharp").quality == IVNC_SHARP);
    CHECK(one(IVNC_K_QUALITY, IVNC_STRING, 0, "best").quality == IVNC_BALANCED);
    CHECK(one(IVNC_K_NETWORK, IVNC_STRING, 0, "fast").network == IVNC_NET_FAST);
    CHECK(one(IVNC_K_NETWORK, IVNC_STRING, 0, "slow").network == IVNC_NET_SLOW);
    CHECK(one(IVNC_K_NETWORK, IVNC_STRING, 0, "best").network == IVNC_NET_AUTO);
    CHECK(one(IVNC_K_NETWORK, IVNC_NUMBER, 2, NULL).network == IVNC_NET_AUTO);
}

static void files(void)
{
    char buf[2048], small[4];
    struct ivnc_prefs p = { 1, 6001, 30, 1, 1, 1, IVNC_FAST, 0, IVNC_NET_SLOW };
    size_t n = ivnc_prefs_xml(&p, buf, sizeof buf);
    CHECK(n > 0 && !ivnc_prefs_xml(&p, buf, 20));
    n = ivnc_prefs_xml(&p, buf, sizeof buf);
    /* validated afterwards with plistlib by tests/check_data.py */
    CHECK(ivnc_write_atomic(in_dir("written.plist"), buf, n, 0644));
    p = ivnc_prefs_defaults();
    n = ivnc_prefs_xml(&p, buf, sizeof buf);
    CHECK(ivnc_write_atomic(in_dir("defaults.plist"), buf, n, 0644));
    p.half = 0;
    n = ivnc_prefs_xml(&p, buf, sizeof buf);
    CHECK(ivnc_write_atomic(in_dir("full.plist"), buf, n, 0644));

    CHECK(ivnc_write_atomic(in_dir("f"), "old", 3, 0644));
    CHECK(ivnc_write_atomic(in_dir("f"), "newer", 5, 0600));
    CHECK(ivnc_read_file(path, buf, sizeof buf) == 5 && !strcmp(buf, "newer"));
    struct stat a, b;
    CHECK(!stat(path, &a) && (a.st_mode & 0777) == 0600);
    CHECK(ivnc_read_file(path, small, sizeof small) == -1);
    CHECK(ivnc_file_present(path));

    CHECK(ivnc_touch_in_place(path, 0644) && !stat(path, &a));
    CHECK(ivnc_touch_in_place(path, 0644) && !stat(path, &b) && a.st_ino == b.st_ino);

    CHECK(ivnc_read_file(in_dir("missing"), buf, sizeof buf) == -1);
    CHECK(!ivnc_file_present(path));
    CHECK(ivnc_read_file(dir, buf, sizeof buf) == -1);
    CHECK(!ivnc_write_atomic(in_dir("no/such/folder"), "x", 1, 0644));
    CHECK(!mkfifo(in_dir("fifo"), 0600));
    CHECK(ivnc_read_file(path, buf, sizeof buf) == -1);
    CHECK(!ivnc_touch_in_place(path, 0644));
    CHECK(!ivnc_file_present(path));
}

static void parsing(void)
{
    struct ivnc_status s = ivnc_status_parse("state=connected port=5901 lan=1 message=ok\n");
    CHECK(s.state == IVNC_CONNECTED && s.port == 5901 && s.lan && !strcmp(s.message, "ok"));
    s = ivnc_status_parse("state=listening port=99999 lan=0 message=");
    CHECK(s.state == IVNC_LISTENING && !s.port && !s.lan && !s.message[0]);
    s = ivnc_status_parse("state=error message=bad<tag>\nstate=connected");
    CHECK(s.state == IVNC_ERROR && !strcmp(s.message, "bad"));
    s = ivnc_status_parse("message=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    CHECK(s.state == IVNC_OFF && strlen(s.message) == 32);
    CHECK(ivnc_status_parse("").state == IVNC_OFF);
    CHECK(ivnc_status_parse(NULL).state == IVNC_OFF);
    CHECK(ivnc_status_parse("state=running").state == IVNC_OFF);
    CHECK(ivnc_status_parse("=== = state= port= lan=").state == IVNC_OFF);

    CHECK(ivnc_status_parse("state=connected codec=h264").codec == IVNC_CODEC_H264);
    CHECK(ivnc_status_parse("state=connected codec=tight pid=1").codec == IVNC_CODEC_SOFTWARE);
    CHECK(ivnc_status_parse("state=connected codec=other").codec == IVNC_CODEC_SOFTWARE);
    const char *codecs[] = { "", " codec=", " codec=none", " codec=h265", " codec=h2640" };
    for (size_t i = 0; i < sizeof codecs / sizeof *codecs; i++) {
        char line[64];
        snprintf(line, sizeof line, "state=connected%s", codecs[i]);
        CHECK(ivnc_status_parse(line).codec == IVNC_CODEC_UNKNOWN);
    }

    CHECK(ivnc_parse_port("5900") == 5900 && ivnc_parse_port("1024") == 1024);
    CHECK(ivnc_parse_port("65535") == 65535);
    const char *bad[] = { "", "1023", "65536", "-1", "59a0", " 5900", "99999999999999999999" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(!ivnc_parse_port(bad[i]));
    CHECK(!ivnc_parse_port(NULL));

    CHECK(ivnc_password_check("secret", "secret") == IVNC_PW_OK);
    CHECK(ivnc_password_check("short", "short") == IVNC_PW_SHORT);
    CHECK(ivnc_password_check("secret1", "secret2") == IVNC_PW_MISMATCH);
    CHECK(ivnc_password_check("s\xc3\xa9" "cret", "") == IVNC_PW_CHARS);
    CHECK(ivnc_password_check("secret\t", "secret\t") == IVNC_PW_CHARS);
    char lng[80] = { 0 };
    memset(lng, 'a', 65);
    CHECK(ivnc_password_check(lng, lng) == IVNC_PW_LONG);
}

static void alive(void)
{
    char line[128];
    struct ivnc_status s = ivnc_status_parse("state=listening port=5900 lan=0 message=x pid=123\n");
    CHECK(s.pid == 123 && !strcmp(s.message, "x"));
    const char *bad[] = { "pid=", "pid=0", "pid=-1", "pid=12a", "pid=999999999999", "" };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        snprintf(line, sizeof line, "state=connected %s", bad[i]);
        s = ivnc_status_parse(line);
        ivnc_status_check(&s, 1);
        CHECK(!s.pid && s.state == IVNC_CONNECTED && !s.stopped);
    }

    pid_t dead = fork();
    if (!dead)
        _exit(0);
    CHECK(dead > 0 && waitpid(dead, NULL, 0) == dead);

    snprintf(line, sizeof line, "state=listening pid=%d", (int)getpid());
    s = ivnc_status_parse(line);
    ivnc_status_check(&s, 1);
    CHECK(s.state == IVNC_LISTENING && !s.stopped);
    s = ivnc_status_parse("state=listening pid=1");     /* EPERM unless root */
    ivnc_status_check(&s, 1);
    CHECK(s.state == IVNC_LISTENING);

    snprintf(line, sizeof line, "state=connected message=x pid=%d", (int)dead);
    s = ivnc_status_parse(line);
    ivnc_status_check(&s, 1);
    CHECK(s.state == IVNC_ERROR && s.stopped && !s.message[0]);
    s = ivnc_status_parse(line);
    ivnc_status_check(&s, 0);
    CHECK(s.state == IVNC_OFF && !s.stopped);
    snprintf(line, sizeof line, "state=error message=port pid=%d", (int)dead);
    s = ivnc_status_parse(line);
    ivnc_status_check(&s, 1);
    CHECK(s.state == IVNC_ERROR && !s.stopped && !strcmp(s.message, "port"));
}

/* the fake server behaves according to the password it reads */
static void process(const char *fake)
{
    CHECK(ivnc_set_password(fake, "saveme", 5000) == IVNC_SAVED);
    CHECK(ivnc_set_password(fake, "exit-3", 5000) == IVNC_REJECT_SHORT);
    CHECK(ivnc_set_password(fake, "exit-4", 5000) == IVNC_REJECT_CHARS);
    CHECK(ivnc_set_password(fake, "exit-1", 5000) == IVNC_FAILED);
    CHECK(ivnc_set_password(fake, "exit-2", 5000) == IVNC_FAILED);
    CHECK(ivnc_set_password(fake, "crash!", 5000) == IVNC_FAILED);
    CHECK(ivnc_set_password(fake, "hang!!", 200) == IVNC_TIMEOUT);
    CHECK(ivnc_set_password(in_dir("nothing"), "secret", 1000) == IVNC_MISSING);
    CHECK(ivnc_set_password(dir, "secret", 1000) == IVNC_MISSING);
    /* a child that ends without reading must not raise SIGPIPE */
    CHECK(ivnc_set_password("/bin/true", "secret", 5000) != IVNC_TIMEOUT);
    close(0);
    CHECK(ivnc_set_password(fake, "saveme", 5000) == IVNC_SAVED);
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    snprintf(dir, sizeof dir, "%s", argv[2]);
    if (!strcmp(argv[1], "prefs"))
        prefs();
    else if (!strcmp(argv[1], "files"))
        files();
    else if (!strcmp(argv[1], "parsing"))
        parsing();
    else if (!strcmp(argv[1], "alive"))
        alive();
    else if (!strcmp(argv[1], "process") && argc > 3)
        process(argv[3]);
    else
        return 2;
    if (!failed)
        printf("ok %s\n", argv[1]);
    return failed;
}
