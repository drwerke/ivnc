/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The Fence and ContinuousUpdates extensions: updates without a request for
 * each, a bound on what is in flight, and the traffic that keeps the Wi-Fi of
 * the device out of power saving while something is going on. */
#ifndef IVNC_FLOW_H
#define IVNC_FLOW_H

#include "flow_window.h"

#include <rfb/rfb.h>
#include <rfb/rfbregion.h>

#include <stdint.h>

enum { FLOW_FENCE_MESSAGE = 248, FLOW_MAX_PAYLOAD = 64 };

struct flow_stats {
    unsigned answers;            /* fences that came back */
    uint64_t delay_ms;           /* their total round trip */
    unsigned worst_ms;
    unsigned worst_in_flight;    /* updates not yet acknowledged */
};

void flow_register(void);        /* once */
void flow_reset(void);           /* for a new client, or none */
/* the Network setting; applies at once, also to the current client */
void flow_set_network(enum flow_network mode);
void flow_forget(rfbClientPtr cl);   /* a client that is going away */

/* Sends what is due: the announcements after SetEncodings and, while 'active',
 * a small fence now and then. Never call it in the middle of an update. */
void flow_poll(rfbClientPtr cl, uint64_t now, int active, int may_write);
/* milliseconds until flow_poll has something to do, or -1 */
int flow_next(uint64_t now, int active);

/* the region the viewer wants to be told about, or NULL */
sraRegionPtr flow_continuous(void);
/* did the viewer offer Fence? */
int flow_fenced(void);
/* may another update be sent? */
int flow_window_open(uint64_t now);
/* to be called after an update of 'bytes': a fence follows it */
void flow_update_sent(rfbClientPtr cl, int bytes, uint64_t now);

const struct flow_stats *flow_stats(void);
/* did the viewer offer the Open H.264 encoding? */
int flow_h264(void);

#endif
