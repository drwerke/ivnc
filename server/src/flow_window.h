/* SPDX-License-Identifier: GPL-3.0-or-later */
/* How much may be in flight with fences, by the network setting and the round
 * trip time. No dependencies, so that it can be tested alone. */
#ifndef IVNC_FLOW_WINDOW_H
#define IVNC_FLOW_WINDOW_H

#include <stdint.h>

/* Network: "auto", "fast" (low latency) or "slow" (smoother on long links) */
enum flow_network { FLOW_AUTO, FLOW_FAST, FLOW_SLOW };

enum {
    FLOW_MIN_UPDATES = 2, FLOW_MAX_UPDATES = 4,    /* not acknowledged */
    FLOW_MIN_BYTES = 64 * 1024,                    /* another one only below this */
    FLOW_MAX_BYTES = 384 * 1024,
    FLOW_RTT_STEP_MS = 50,                         /* one more update each */
    FLOW_BASE_PERIOD_MS = 2000,                    /* see struct flow_base */
};

/* rtt_ms: the base round trip, 0 if not known yet */
void flow_window_for(enum flow_network mode, unsigned rtt_ms, unsigned *updates, int *bytes);

/* The base round trip, without the time spent in queues: the shortest ping of
 * this period and of the one before, so that it can rise again when the path
 * changes. All zeros to begin with; a minimum of 0 means no ping. */
struct flow_base {
    uint64_t started;            /* of the current period */
    unsigned current, previous;  /* minimum of each, ms */
};

void flow_base_sample(struct flow_base *b, uint64_t now_ms, unsigned rtt_ms);
/* 0 before the first ping */
unsigned flow_base_rtt(const struct flow_base *b);

#endif
