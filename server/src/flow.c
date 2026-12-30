/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fence and ContinuousUpdates, as an extension of LibVNCServer. The message
 * formats are those of the community RFB protocol specification. */
#include "flow.h"
#include "backend.h"

#include <stdlib.h>
#include <string.h>

enum {
    ENCODING_H264 = 50,
    ENCODING_FENCE = -312,
    ENCODING_CONTINUOUS = -313,
    CONTINUOUS_MESSAGE = 150,    /* both directions */

    BLOCK_BEFORE = 1, BLOCK_AFTER = 2,

    PING_MS = 40,                /* the radio sleeps after longer pauses */
    MAX_PINGS = 12,
    GIVE_UP_MS = 5000,           /* a fence this old will not come back */

    KIND_UPDATE = 'u', KIND_PING = 'p',
    SLOTS = 16,
};
#define REQUEST 0x80000000u

static struct {
    int fence, continuous, h264; /* asked for by the viewer */
    int announce_fence, announce_continuous;
    int enabled;                 /* continuous updates are on */
    sraRegionPtr region;

    struct slot { uint32_t number; uint64_t sent; int bytes; } update[SLOTS], ping[SLOTS];
    uint32_t updates, updates_answered, pings, pings_answered;
    int bytes_in_flight;
    uint64_t last_sent;
    struct flow_stats stats;
    struct flow_base base;       /* round trip of the pings, without queueing */
} f;

/* a setting, not part of a client: flow_reset leaves it */
static enum flow_network network = FLOW_AUTO;

void flow_set_network(enum flow_network mode)
{
    network = mode;
}

void flow_reset(void)
{
    if (f.region)
        sraRgnDestroy(f.region);
    memset(&f, 0, sizeof f);
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

static uint32_t get32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static int send_fence(rfbClientPtr cl, uint32_t flags, const void *payload, int len)
{
    unsigned char m[9 + FLOW_MAX_PAYLOAD] = { FLOW_FENCE_MESSAGE };
    put32(m + 4, flags);
    m[8] = len;
    if (len)
        memcpy(m + 9, payload, len);
    if (rfbWriteExact(cl, (char *)m, 9 + len) > 0)
        return 1;
    rfbCloseClient(cl);
    return 0;
}

static void send_end_of_continuous(rfbClientPtr cl)
{
    char m = (char)CONTINUOUS_MESSAGE;
    if (rfbWriteExact(cl, &m, 1) <= 0)
        rfbCloseClient(cl);
}

/* a request of ours, with its number */
static int ask(rfbClientPtr cl, int kind, uint32_t number)
{
    unsigned char payload[5] = { kind };
    put32(payload + 1, number);
    return send_fence(cl, REQUEST | BLOCK_BEFORE, payload, sizeof payload);
}

static void answered(const unsigned char *payload, int len, uint64_t now)
{
    if (len != 5 || (payload[0] != KIND_UPDATE && payload[0] != KIND_PING))
        return;
    int update = payload[0] == KIND_UPDATE;
    uint32_t number = get32(payload + 1);
    uint32_t sent = update ? f.updates : f.pings;
    uint32_t *done = update ? &f.updates_answered : &f.pings_answered;
    struct slot *slot = (update ? f.update : f.ping) + number % SLOTS;
    /* only one that was sent and not answered yet */
    if (number - *done >= sent - *done || slot->number != number)
        return;

    unsigned ms = (unsigned)(now - slot->sent);
    f.stats.answers++;
    f.stats.delay_ms += ms;
    if (ms > f.stats.worst_ms)
        f.stats.worst_ms = ms;
    /* only pings: the fence of an update also waits for the update to arrive */
    if (!update)
        flow_base_sample(&f.base, now, ms);
    /* answers come in order: the earlier ones are over too */
    while (*done != number + 1) {
        if (update)
            f.bytes_in_flight -= f.update[*done % SLOTS].bytes;
        ++*done;
    }
}

int flow_window_open(uint64_t now)
{
    uint32_t waiting = f.updates - f.updates_answered;
    if (!f.fence || !waiting)
        return 1;
    if (now - f.update[f.updates_answered % SLOTS].sent > GIVE_UP_MS) {
        f.updates_answered = f.updates;
        f.bytes_in_flight = 0;
        return 1;
    }
    unsigned updates;
    int bytes;
    flow_window_for(network, flow_base_rtt(&f.base), &updates, &bytes);
    return waiting < updates && f.bytes_in_flight < bytes;
}

void flow_update_sent(rfbClientPtr cl, int bytes, uint64_t now)
{
    f.last_sent = now;
    if (!f.fence || f.updates - f.updates_answered >= SLOTS || !ask(cl, KIND_UPDATE, f.updates))
        return;
    f.update[f.updates % SLOTS] = (struct slot){ f.updates, now, bytes };
    f.updates++;
    f.bytes_in_flight += bytes;
    if (f.updates - f.updates_answered > f.stats.worst_in_flight)
        f.stats.worst_in_flight = f.updates - f.updates_answered;
}

static int ping_due(uint64_t now, int active)
{
    if (!f.fence || !active)
        return 0;
    /* a viewer that does not answer is not flooded */
    if (f.pings - f.pings_answered >= MAX_PINGS &&
        now - f.ping[(f.pings - 1) % SLOTS].sent < GIVE_UP_MS)
        return 0;
    return 1;
}

void flow_poll(rfbClientPtr cl, uint64_t now, int active, int may_write)
{
    if (f.announce_fence) {
        f.announce_fence = 0;
        send_fence(cl, REQUEST, NULL, 0);
    }
    /* continuous updates rely on fences: announce them only with those */
    if (f.announce_continuous && f.fence && cl->sock != RFB_INVALID_SOCKET) {
        f.announce_continuous = 0;
        send_end_of_continuous(cl);
    }
    if (!may_write || cl->sock == RFB_INVALID_SOCKET || !ping_due(now, active) ||
        now - f.last_sent < PING_MS)
        return;
    if (f.pings - f.pings_answered >= MAX_PINGS)
        f.pings_answered = f.pings;
    if (ask(cl, KIND_PING, f.pings)) {
        f.ping[f.pings % SLOTS] = (struct slot){ f.pings, now, 0 };
        f.pings++;
        f.last_sent = now;
    }
}

int flow_next(uint64_t now, int active)
{
    if (f.announce_fence || (f.announce_continuous && f.fence))
        return 0;
    if (!ping_due(now, active))
        return -1;
    return now - f.last_sent >= PING_MS ? 0 : (int)(f.last_sent + PING_MS - now);
}

sraRegionPtr flow_continuous(void)
{
    return f.enabled ? f.region : NULL;
}

const struct flow_stats *flow_stats(void)
{
    return &f.stats;
}

int flow_fenced(void)
{
    return f.fence;
}

int flow_h264(void)
{
    return f.h264;
}

/* ---- the extension ---- */

static rfbBool enable_encoding(rfbClientPtr cl, void **data, int encoding)
{
    (void)cl;
    (void)data;
    if (encoding == ENCODING_H264) {
        f.h264 = 1;
        return TRUE;
    }
    if (encoding == ENCODING_FENCE) {
        if (!f.fence)
            f.fence = f.announce_fence = 1;
        return TRUE;
    }
    if (encoding == ENCODING_CONTINUOUS) {
        if (!f.continuous)
            f.continuous = f.announce_continuous = 1;
        return TRUE;
    }
    return FALSE;
}

/* reads the rest of a message; closes the connection if it cannot */
static int rest(rfbClientPtr cl, void *out, int len)
{
    if (!len || rfbReadExact(cl, out, len) > 0)
        return 1;
    rfbCloseClient(cl);
    return 0;
}

static rfbBool handle_message(rfbClientPtr cl, void *data, const rfbClientToServerMsg *msg)
{
    (void)data;
    if (msg->type == FLOW_FENCE_MESSAGE && f.fence) {
        unsigned char head[8], payload[FLOW_MAX_PAYLOAD];
        if (!rest(cl, head, sizeof head))
            return TRUE;
        uint32_t flags = get32(head + 3);
        int len = head[7];
        if (len > FLOW_MAX_PAYLOAD) {
            rfbCloseClient(cl);
            return TRUE;
        }
        if (!rest(cl, payload, len))
            return TRUE;
        /* messages are handled one after the other, so both kinds of blocking
         * hold by themselves; SyncNext is not offered */
        if (flags & REQUEST)
            send_fence(cl, flags & (BLOCK_BEFORE | BLOCK_AFTER), payload, len);
        else
            answered(payload, len, mono_ms());
        return TRUE;
    }
    if (msg->type == CONTINUOUS_MESSAGE && f.continuous && f.fence) {
        unsigned char m[9];             /* enable, x, y, width, height */
        if (!rest(cl, m, sizeof m))
            return TRUE;
        int x = m[1] << 8 | m[2], y = m[3] << 8 | m[4];
        int w = m[5] << 8 | m[6], h = m[7] << 8 | m[8];
        int width = cl->scaledScreen->width, height = cl->scaledScreen->height;
        x = x < width ? x : width;
        y = y < height ? y : height;
        w = w < width - x ? w : width - x;
        h = h < height - y ? h : height - y;
        if (f.region)
            sraRgnDestroy(f.region);
        f.region = NULL;
        sraRgnMakeEmpty(cl->requestedRegion);
        f.enabled = m[0] != 0;
        if (f.enabled)
            f.region = sraRgnCreateRect(x, y, x + w, y + h);
        else
            send_end_of_continuous(cl);
        return TRUE;
    }
    return FALSE;                       /* the library closes the connection */
}

static int encodings[] = { ENCODING_H264, ENCODING_FENCE, ENCODING_CONTINUOUS, 0 };

static rfbProtocolExtension extension = {
    .pseudoEncodings = encodings,
    .enablePseudoEncoding = enable_encoding,
    .handleMessage = handle_message,
};

void flow_forget(rfbClientPtr cl)
{
    /* the library never frees the node of an enabled extension, not even in
     * rfbDisableExtension: unlink and free it here */
    for (rfbExtensionData **p = &cl->extensions; *p; p = &(*p)->next)
        if ((*p)->extension == &extension) {
            rfbExtensionData *node = *p;
            *p = node->next;
            free(node);
            break;
        }
    flow_reset();
}

void flow_register(void)
{
    rfbRegisterProtocolExtension(&extension);
}
