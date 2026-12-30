/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The update window and the Network setting. usage: window_test <work file> */
#include "flow_window.h"
#include "settings.h"

#include <stdio.h>

static int failed;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failed = 1; } } while (0)

static void window(enum flow_network mode, unsigned rtt, unsigned updates, int kb)
{
    unsigned n;
    int bytes;
    flow_window_for(mode, rtt, &n, &bytes);
    if (n != updates || bytes != kb * 1024) {
        printf("FAIL mode %d, %u ms: %u updates, %d bytes\n", mode, rtt, n, bytes);
        failed = 1;
    }
}

/* the Network read from a file with this value, NULL for no key */
static int network(const char *path, const char *value)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return -1;
    fputs("<plist><dict><key>Enabled</key><true/>", f);
    if (value)
        fprintf(f, "<key>Network</key>%s", value);
    fputs("</dict></plist>", f);
    fclose(f);
    struct settings s = settings_defaults();
    settings_from_file(&s, path);
    CHECK(s.enabled);
    return s.network;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;

    window(FLOW_AUTO, 0, 2, 64);           /* not known yet */
    window(FLOW_AUTO, 40, 2, 64);
    window(FLOW_AUTO, 49, 2, 64);
    window(FLOW_AUTO, 50, 3, 224);
    window(FLOW_AUTO, 99, 3, 224);
    window(FLOW_AUTO, 100, 4, 384);
    window(FLOW_AUTO, 5000, 4, 384);
    window(FLOW_FAST, 500, 2, 64);
    window(FLOW_SLOW, 0, 4, 384);

    struct flow_base b = { 0 };                     /* no pings */
    CHECK(flow_base_rtt(&b) == 0);
    window(FLOW_AUTO, flow_base_rtt(&b), 2, 64);

    uint64_t t = 1000;                              /* a long, steady path */
    for (; t < 11000; t += 40)
        flow_base_sample(&b, t, 150);
    window(FLOW_AUTO, flow_base_rtt(&b), 4, 384);

    b = (struct flow_base){ 0 };                    /* queueing on a short path */
    for (int i = 0; i < 500; i++, t += 40) {
        flow_base_sample(&b, t, i & 1 ? 500 : 20);
        CHECK(flow_base_rtt(&b) == 20);
    }
    window(FLOW_AUTO, flow_base_rtt(&b), 2, 64);

    uint64_t rose = t;                              /* the path gets longer */
    while (flow_base_rtt(&b) < 100 && t < rose + 10000) {
        flow_base_sample(&b, t, 150);
        t += 40;
    }
    CHECK(t - rose <= 2 * FLOW_BASE_PERIOD_MS + 40);
    window(FLOW_AUTO, flow_base_rtt(&b), 4, 384);

    flow_base_sample(&b, t + 60000, 20);            /* after a pause */
    CHECK(flow_base_rtt(&b) == 20);

    CHECK(network(argv[1], NULL) == FLOW_AUTO);
    CHECK(network(argv[1], "<string>auto</string>") == FLOW_AUTO);
    CHECK(network(argv[1], "<string>fast</string>") == FLOW_FAST);
    CHECK(network(argv[1], "<string>slow</string>") == FLOW_SLOW);
    CHECK(network(argv[1], "<string>best</string>") == FLOW_AUTO);
    CHECK(network(argv[1], "<integer>2</integer>") == FLOW_AUTO);

    puts(failed ? "window test: failed" : "window test: ok");
    return failed;
}
