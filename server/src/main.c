/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include "hid.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int usage(void)
{
    fputs("usage: ivnc-probe <command> [options]\n"
          "  info\n"
          "  shot <file.png|file.ppm> [render|fb]\n"
          "  bench [render|fb] [seconds<=10] [--fps N]\n"
          "  listen [seconds<=10]          print real HID events (sends nothing)\n"
          "  tap <x> <y>                   SENDS INPUT, coordinates 0..1\n"
          "  drag <x1> <y1> <x2> <y2> <ms> SENDS INPUT\n"
          "  button home|lock              SENDS INPUT\n"
          "  key <ascii char>              SENDS INPUT\n"
          "options: --size WxH  --global  --gs (button only)  --dry-run\n"
          "         --sender ID (0 = unset)  --hold MS (tap/button, <=1000)\n", stderr);
    return EXIT_USAGE;
}

static int number(const char *s, double min, double max, double *out)
{
    char *end;
    double v = strtod(s, &end);
    if (!*s || *end || !(v >= min && v <= max)) {
        fprintf(stderr, "bad value '%s' (expected %g..%g)\n", s, min, max);
        return 0;
    }
    *out = v;
    return 1;
}

int main(int argc, char **argv)
{
    struct options o = { 0 };
    o.sender = HID_DEFAULT_SENDER;
    o.hold_ms = 60;

    char *args[8];
    int n = 0;
    double v;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        /* a lone "-x" may be the argument of "key" */
        if (strncmp(a, "--", 2) || !a[2]) {
            if (n == 8)
                return usage();
            args[n++] = argv[i];
        } else if (!strcmp(a, "--gs")) {
            o.use_gs = 1;
        } else if (!strcmp(a, "--dry-run")) {
            o.dry_run = 1;
        } else if (!strcmp(a, "--global")) {
            o.global_surface = 1;
        } else if (!strcmp(a, "--fps") && i + 1 < argc) {
            if (!number(argv[++i], 1, 60, &v))
                return EXIT_USAGE;
            o.fps = (int)v;
        } else if (!strcmp(a, "--hold") && i + 1 < argc) {
            if (!number(argv[++i], 10, 1000, &v))
                return EXIT_USAGE;
            o.hold_ms = (int)v;
        } else if (!strcmp(a, "--sender") && i + 1 < argc) {
            char *end;
            o.sender = strtoull(argv[++i], &end, 0);
            if (*end)
                return usage();
        } else if (!strcmp(a, "--size") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &o.width, &o.height) != 2 ||
                o.width < 16 || o.height < 16 || o.width > 2048 || o.height > 2048)
                return usage();
        } else {
            return usage();
        }
    }
    if (!n)
        return usage();

    setvbuf(stdout, NULL, _IOLBF, 0);
    umask(077);   /* screenshots are private */

    const char *cmd = args[0];
    if (!strcmp(cmd, "info") && n == 1) {
        alarm(8);
        return cmd_info(&o);
    }
    if (!strcmp(cmd, "shot") && (n == 2 || n == 3))
        return cmd_shot(&o, args[1], n == 3 ? args[2] : "render");
    if (!strcmp(cmd, "bench") && n <= 3) {
        const char *method = "render";
        double seconds = 5;
        int i = 1;
        if (i < n && (!strcmp(args[i], "render") || !strcmp(args[i], "fb")))
            method = args[i++];
        if (i < n && !number(args[i++], 0.5, 10, &seconds))
            return EXIT_USAGE;
        return i == n ? cmd_bench(&o, method, seconds) : usage();
    }
    if (!strcmp(cmd, "listen") && n <= 2) {
        double seconds = 5;
        if (n == 2 && !number(args[1], 0.5, 10, &seconds))
            return EXIT_USAGE;
        return cmd_listen(&o, seconds);
    }
    if (!strcmp(cmd, "tap") && n == 3) {
        double x, y;
        if (!number(args[1], 0, 1, &x) || !number(args[2], 0, 1, &y))
            return EXIT_USAGE;
        return cmd_tap(&o, x, y);
    }
    if (!strcmp(cmd, "drag") && n == 6) {
        double c[4], ms;
        for (int i = 0; i < 4; i++)
            if (!number(args[1 + i], 0, 1, &c[i]))
                return EXIT_USAGE;
        if (!number(args[5], 20, 10000, &ms))
            return EXIT_USAGE;
        return cmd_drag(&o, c[0], c[1], c[2], c[3], (int)ms);
    }
    if (!strcmp(cmd, "button") && n == 2 &&
        (!strcmp(args[1], "home") || !strcmp(args[1], "lock")))
        return cmd_button(&o, args[1]);
    if (!strcmp(cmd, "key") && n == 2 && strlen(args[1]) == 1)
        return cmd_key(&o, (unsigned char)args[1][0]);
    return usage();
}
