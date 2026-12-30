/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "flow_window.h"

void flow_window_for(enum flow_network mode, unsigned rtt_ms, unsigned *updates, int *bytes)
{
    unsigned n = FLOW_MIN_UPDATES;
    if (mode == FLOW_SLOW)
        n = FLOW_MAX_UPDATES;
    else if (mode != FLOW_FAST)
        n += rtt_ms / FLOW_RTT_STEP_MS;
    if (n > FLOW_MAX_UPDATES)
        n = FLOW_MAX_UPDATES;
    *updates = n;
    *bytes = FLOW_MIN_BYTES + (int)(n - FLOW_MIN_UPDATES) *
             ((FLOW_MAX_BYTES - FLOW_MIN_BYTES) / (FLOW_MAX_UPDATES - FLOW_MIN_UPDATES));
}

void flow_base_sample(struct flow_base *b, uint64_t now_ms, unsigned rtt_ms)
{
    uint64_t age = now_ms - b->started;
    if (!flow_base_rtt(b) || age >= 2 * FLOW_BASE_PERIOD_MS) {
        /* the first ping, or the first after a long pause */
        b->previous = b->current = 0;
        b->started = now_ms;
    } else if (age >= FLOW_BASE_PERIOD_MS) {
        b->previous = b->current;
        b->current = 0;
        b->started += FLOW_BASE_PERIOD_MS;
    }
    if (!rtt_ms)
        rtt_ms = 1;              /* 0 stands for none */
    if (!b->current || rtt_ms < b->current)
        b->current = rtt_ms;
}

unsigned flow_base_rtt(const struct flow_base *b)
{
    if (!b->previous || (b->current && b->current < b->previous))
        return b->current;
    return b->previous;
}
