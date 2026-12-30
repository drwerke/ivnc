/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ivncd: a small VNC server for iOS 6. One thread, one client at a time.
 * The screen is captured only while an authenticated client is waiting for an
 * update. */
#include "backend.h"
#include "flow.h"
#include "input_map.h"
#include "passwd.h"
#include "screen.h"
#include "settings.h"
#include "status.h"
#include "video_params.h"

#include <rfb/rfb.h>
#include <rfb/rfbregion.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#ifdef __linux__
#include <linux/sockios.h>
#include <sys/ioctl.h>
#endif
#include <unistd.h>

#define IVNC_VERSION "0.1.2"

enum {
    IDLE_INTERVAL_MS = 500,      /* still screen: 2 captures per second */
    BLACK_INTERVAL_MS = 1000,    /* screen off */
    RETRY_INTERVAL_MS = 2000,    /* capture failed */
    INPUT_SETTLE_MS = 30,        /* let the UI react before looking */
    MAX_WAIT_MS = 500,
    MAX_RECTS = 256,
    SEND_BUFFER = 64 * 1024,     /* what the kernel may hold for the viewer */
    BACKLOG_MAX = 16 * 1024,     /* more unsent than this: do not capture yet */
    BACKLOG_FENCED = 48 * 1024,  /* with fences bounding what is in flight */
    SEND_TIMEOUT_MS = 5000,      /* no room at all for this long: give up */
    REFINE_ROWS = 64,            /* lossless refinement goes band by band */
    ACTIVE_MS = 3000,            /* keep the radio awake this long after activity */
    QUIET_MS = 150,              /* framebuffer unchanged this long: render once */
    MOTION_CHECK_MS = 5000,      /* and this often in motion that no input explains */
    INPUT_RECENT_MS = 1000,
    MOTION_POLL_MS = 8,          /* framebuffer unchanged: look again soon */
    REENTER_MS = 2000,           /* after a pause one change is motion again */
    FB_PAUSE_MS = 10000,         /* when the framebuffer does not follow */
    VIDEO_RETRY_MS = 5000,       /* after the encoder failed */
    /* what the hardware composes on its own (camera preview, films) is black
     * in the framebuffer */
    BLACK_MARGIN = 25,           /* thousandths of the screen */
    BLACK_RECHECK_MS = 2000,     /* a dark screen in motion: render this often */
    BLIND_PAUSE_MS = 2000,       /* before the framebuffer is tried again */
};

/* added to LibVNCServer by patches/performance */
extern int (*rfbWriteHook)(rfbClientPtr cl, int blocked);
extern void (*rfbJpegHook)(rfbClientPtr cl, int x, int y, int w, int h);

/* shortened by the PC tests */
static int idle_release_ms = 30000, lock_step_ms = 1000, handshake_ms = 10000;

static volatile sig_atomic_t stop, reload, client_fd = -1, in_capture;
static int capture_limit_s = 15;

/* The watchdog. alarm() counts real time, which goes on while the device
 * sleeps; the limit is meant in the time the program could run, which is that of
 * mono_ms(). */
static volatile uint64_t armed_at;
static volatile unsigned limit_ms;

static void arm(unsigned seconds)
{
    alarm(0);
    armed_at = mono_ms();
    limit_ms = seconds * 1000;
    alarm(seconds);
}

static void disarm(void)
{
    alarm(0);
}

/* times in microseconds */
struct meter { uint64_t total, max; unsigned n; };

/* where the time goes while the screen is in motion */
struct motion_profile {
    unsigned periods, turns, polls, same, sent, doubts, blind;
    uint64_t wall, cpu, started, cpu_started, last_sent;
    struct meter hash, encode, write, gap, oversleep, backlog, window, check, quiet,
                 outside;          /* changed render frames out of motion */
};

static struct {
    rfbScreenInfoPtr screen;
    rfbClientPtr client;
    char password[9];
    struct settings set;
    int dev_width, dev_height, width, height, half, injecting;
    uint32_t *fb, *frame;

    uint64_t connected_at, last_capture, next_capture, still_since;
    int authenticated, have_frame, capture_open;
    int interval;

    int failures;
    uint64_t locked_until;

    unsigned captures, changes, blacks, keys, pointers;
    const char *keyboard;
    uint64_t capture_ms, blocked_ms;

    sraRegionPtr lossy;           /* what the viewer has only as JPEG */
    uint64_t changed_at;          /* last change of the screen or input */
    int lossless;                 /* the coming update is a refinement */
    unsigned refines, updates;
    uint64_t update_bytes, encode_ms;

    int no_h264;                  /* --h264 off */
    int video;                    /* the encoder is open */
    int reset_stream;             /* the next frame starts a new stream */
    int key_wanted;               /* the viewer asked for everything again */
    int moving, run, correction, no_fb, stint, strikes;
    uint64_t quiet_since, checked_at, video_retry_at, fb_paused_until;
    int black_ref;                /* thousandths: the truth, from the last render */
    int black_strikes;            /* renders in a row that the framebuffer belied */
    uint64_t rendered_at;
    unsigned video_frames, video_fb_frames;
    uint64_t video_bytes, video_us;
    uint64_t input_at, motion_ended;
    uint64_t gate_since;          /* a frame is due but held back since then */
    int gate_window;              /* ... by the fences, not the socket */
    struct motion_profile prof;
} s;

static const char *config_path;

static void quiet_log(const char *format, ...)
{
    (void)format;   /* library messages quote data sent by the peer */
}

static void on_stop(int sig)
{
    (void)sig;
    stop = 1;
}

/* A peer stalled in the middle of a message: cut the connection, which ends the
 * blocking read. A capture that never returns: say so, release the input and
 * leave. */
static void on_alarm(int sig)
{
    (void)sig;
    int saved = errno;
    uint64_t passed = mono_ms() - armed_at;
    if (passed + 100 < limit_ms) {             /* the device has slept */
        alarm((unsigned)((limit_ms - passed + 999) / 1000));
        errno = saved;
        return;
    }
    if (in_capture) {
        static const char text[] = "screen capture or encoder stuck: giving up\n";
        if (write(STDERR_FILENO, text, sizeof text - 1) < 0) {
            /* nothing to do about it */
        }
        status_stuck();
        input_release_all();   /* best effort, the process is stuck */
        _exit(1);
    }
    if (client_fd >= 0)
        shutdown(client_fd, SHUT_RDWR);
    errno = saved;
}

static void on_reload(int sig)
{
    (void)sig;
    reload = 1;
}

static void catch_signal(int sig, void (*handler)(int))
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = handler;
    if (sig == SIGALRM)          /* an early one must not disturb anything */
        sa.sa_flags = SA_RESTART;
    sigaction(sig, &sa, NULL);
}

static void report(const char *state, const char *message)
{
    status_set(state, s.set.port, s.set.lan, message);
}

/* ---- client ---- */

static rfbBool check_password(rfbClientPtr cl, const char *response, int len)
{
    unsigned char expected[CHALLENGESIZE], diff = 0;
    if (len != CHALLENGESIZE)
        return FALSE;
    memcpy(expected, cl->authChallenge, CHALLENGESIZE);
    rfbEncryptBytes(expected, s.password);
    for (int i = 0; i < CHALLENGESIZE; i++)
        diff |= expected[i] ^ (unsigned char)response[i];
    if (!diff) {
        s.failures = 0;
        s.locked_until = 0;
        return TRUE;
    }
    if (s.failures < 7)
        s.failures++;
    int delay = lock_step_ms << (s.failures - 1);
    if (delay > 60 * lock_step_ms)
        delay = 60 * lock_step_ms;
    s.locked_until = mono_ms() + delay;
    fprintf(stderr, "wrong password: new connections refused for %d ms\n", delay);
    return FALSE;
}

static int frame_interval(void);
static void close_video(void);

static void measure(struct meter *m, uint64_t us)
{
    m->n++;
    m->total += us;
    if (us > m->max)
        m->max = us;
}

/* user and system time of this process */
static uint64_t cpu_us(void)
{
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    return (uint64_t)(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000000 +
           u.ru_utime.tv_usec + u.ru_stime.tv_usec;
}

static void set_motion(int on)
{
    if (on == s.moving)
        return;
    s.moving = on;
    if (on) {
        s.prof.periods++;
        s.prof.started = mono_us();
        s.prof.cpu_started = cpu_us();
        s.prof.last_sent = 0;
    } else {
        s.prof.wall += mono_us() - s.prof.started;
        s.prof.cpu += cpu_us() - s.prof.cpu_started;
        s.motion_ended = mono_ms();
    }
}

static void print_meter(const char *name, const struct meter *m)
{
    fprintf(stderr, "  %-22s %6u x %6.1f ms avg %6.1f max %8.0f ms total\n", name, m->n,
            m->n ? m->total / 1000.0 / m->n : 0.0, m->max / 1000.0, m->total / 1000.0);
}

static void print_profile(void)
{
    const struct motion_profile *p = &s.prof;
    if (!p->periods)
        return;
    double seconds = p->wall / 1e6 + 1e-6;
    fprintf(stderr, "motion: %u periods, %.1f s, %u loop turns, CPU of ivncd %.0f%%\n",
            p->periods, p->wall / 1e6, p->turns, p->cpu / 1e4 / seconds);
    fprintf(stderr, "  framebuffer looks %u, unchanged %u; frames sent %u (%.1f/s)\n",
            p->polls, p->same, p->sent, p->sent / seconds);
    fprintf(stderr, "  too black to be trusted %u times, not to be used %u\n", p->doubts,
            p->blind);
    print_meter("hash", &p->hash);
    print_meter("encode", &p->encode);
    print_meter("write", &p->write);
    print_meter("between frames", &p->gap);
    print_meter("oversleep", &p->oversleep);
    print_meter("held: socket backlog", &p->backlog);
    print_meter("held: fence window", &p->window);
    print_meter("render check", &p->check);
    print_meter("render after a pause", &p->quiet);
    print_meter("renders out of motion", &p->outside);
}

static void on_client_gone(rfbClientPtr cl)
{
    if (cl != s.client)
        return;
    client_fd = -1;
    s.client = NULL;
    power_hold(0);
    input_release_all();
    if (s.injecting)
        inj_keyboard_idle();
    close_video();
    if (s.capture_open)
        cap_close();
    s.capture_open = 0;
    memset(s.fb, 0, (size_t)s.width * s.height * 4);
    if (s.authenticated)
        fprintf(stderr, "session: %.1f s, %u captures (%.1f ms avg), %u changed, %u black, "
                "%u key and %u pointer events\n",
                (mono_ms() - s.connected_at) / 1000.0, s.captures,
                s.captures ? (double)s.capture_ms / s.captures : 0.0,
                s.changes, s.blacks, s.keys, s.pointers);
    if (s.authenticated && s.updates) {
        const struct flow_stats *f = flow_stats();
        fprintf(stderr, "updates: %u (%.1f/s), %.1f KB and %.1f ms of encoding each, "
                "%u refinements\n", s.updates,
                s.updates * 1000.0 / (mono_ms() - s.connected_at + 1),
                s.update_bytes / 1024.0 / s.updates, (double)s.encode_ms / s.updates,
                s.refines);
        if (f->answers)
            fprintf(stderr, "fences: round trip %.0f ms avg, %u ms max, %u updates in flight "
                    "at most\n", (double)f->delay_ms / f->answers, f->worst_ms,
                    f->worst_in_flight);
    }
    if (s.authenticated && s.video_frames)
        fprintf(stderr, "h264: %u frames (%u from the framebuffer), %.1f KB and %.1f ms "
                "each\n", s.video_frames, s.video_fb_frames,
                s.video_bytes / 1024.0 / s.video_frames,
                s.video_us / 1000.0 / s.video_frames);
    if (s.authenticated)
        print_profile();
    flow_forget(cl);
    status_codec("none");
    fputs("client disconnected\n", stderr);
    if (!stop && !reload)
        report("listening", "ok");
}

static void on_update_request(rfbClientPtr cl, rfbFramebufferUpdateRequestMsg *msg)
{
    (void)cl;
    if (!msg->incremental)     /* the stream starts over with a key frame */
        s.key_wanted = 1;
    if (!msg->incremental)     /* do not answer with an old frame */
        s.next_capture = s.last_capture + frame_interval();
}

static enum rfbNewClientAction on_new_client(rfbClientPtr cl)
{
    if (s.client) {
        fputs("second client refused\n", stderr);
        return RFB_CLIENT_REFUSE;
    }
    if (mono_ms() < s.locked_until) {
        fputs("connection refused: waiting after a wrong password\n", stderr);
        return RFB_CLIENT_REFUSE;
    }
    int on = 1, size = SEND_BUFFER;
    setsockopt(cl->sock, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    setsockopt(cl->sock, SOL_SOCKET, SO_SNDBUF, &size, sizeof size);
    setsockopt(cl->sock, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
#if defined(TCP_KEEPALIVE)
    int idle = 30;
    setsockopt(cl->sock, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof idle);
#elif defined(TCP_KEEPIDLE)
    int idle = 30;
    setsockopt(cl->sock, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
#endif
    cl->clientGoneHook = on_client_gone;
    cl->clientFramebufferUpdateRequestHook = on_update_request;
    cl->viewOnly = s.set.view_only;
    s.client = cl;
    client_fd = cl->sock;
    s.connected_at = mono_ms();
    s.authenticated = s.have_frame = 0;
    s.still_since = s.changed_at = s.connected_at;
    sraRgnMakeEmpty(s.lossy);
    s.refines = s.updates = 0;
    s.update_bytes = s.encode_ms = 0;
    flow_reset();
    s.moving = s.run = s.correction = s.key_wanted = s.no_fb = s.stint = s.strikes = s.black_strikes = 0;
    s.video_retry_at = s.fb_paused_until = 0;
    s.video_frames = s.video_fb_frames = 0;
    s.video_bytes = s.video_us = 0;
    s.input_at = s.motion_ended = s.gate_since = 0;
    memset(&s.prof, 0, sizeof s.prof);
    s.last_capture = s.next_capture = 0;
    s.interval = frame_interval();
    s.captures = s.changes = s.blacks = s.keys = s.pointers = 0;
    s.capture_ms = s.blocked_ms = 0;
    fputs("client connected\n", stderr);
    return RFB_CLIENT_ACCEPT;
}

/* The viewer's quality and compression requests are honoured up to a ceiling:
 * on this CPU high zlib levels cost far more time than the bytes they save.
 * Without a quality request Tight stays lossless. */
static void limit_encoding(rfbClientPtr cl)
{
    cl->zlibCompressLevel = 1;
    cl->tightCompressLevel = 1;
    if (cl->turboQualityLevel > s.set.quality)
        cl->turboQualityLevel = s.set.quality;
    /* 0 is 4:4:4, 1 is 4:2:0, 2 is 4:2:2; above quality 90 the client decides */
    if (s.set.quality <= 90 && cl->turboSubsampLevel == 0)
        cl->turboSubsampLevel = s.set.quality > 50 ? 2 : 1;
    else if (s.set.quality <= 50 && cl->turboSubsampLevel == 2)
        cl->turboSubsampLevel = 1;
}

static void jpeg_sent(rfbClientPtr cl, int x, int y, int w, int h)
{
    (void)cl;
    sraRegionPtr r = sraRgnCreateRect(x, y, x + w, y + h);
    sraRgnOr(s.lossy, r);
    sraRgnDestroy(r);
}

/* how long the screen has to be still before it is made exact */
static uint64_t refine_delay(void)
{
    return s.set.quality >= QUALITY_SHARP ? 300 : s.set.quality <= QUALITY_FAST ? 1000 : 500;
}

/* After a quiet moment, has the next band of what went out as JPEG sent again. */
static void refine(uint64_t now)
{
    s.lossless = 0;
    if (s.moving || sraRgnEmpty(s.lossy) || now - s.changed_at < refine_delay())
        return;
    sraRegionPtr box = sraRgnBBox(s.lossy);
    sraRectangleIterator *i = sraRgnGetIterator(box);
    sraRect r;
    if (sraRgnIteratorNext(i, &r)) {
        sraRegionPtr band = sraRgnCreateRect(0, r.y1, s.width, r.y1 + REFINE_ROWS);
        sraRgnAnd(band, s.lossy);
        rfbMarkRegionAsModified(s.screen, band);
        sraRgnDestroy(band);
        s.lossless = 1;
    }
    sraRgnReleaseIterator(i);
    sraRgnDestroy(box);
}

/* can this session be sent as H.264? */
static int video_fits(void)
{
    return s.client && s.set.hardware && !s.no_h264 && flow_h264() &&
           s.client->format.bitsPerPixel == 32 && cap_video(s.half) &&
           video_supports(s.width, s.height);
}

static int video_now(uint64_t now)
{
    return video_fits() && (s.video || now >= s.video_retry_at);
}

static int frame_interval(void)
{
    int fps = s.set.fps;
    if (!video_now(mono_ms()) && fps > MAX_SOFTWARE_FPS)
        fps = MAX_SOFTWARE_FPS;
    return 1000 / fps;
}

/* input brings the capture rate back at once */
static void wake_capture(uint64_t now)
{
    s.still_since = s.changed_at = s.input_at = now;
    s.interval = frame_interval();
    uint64_t at = now + INPUT_SETTLE_MS;
    if (at < s.last_capture + s.interval)
        at = s.last_capture + s.interval;
    if (s.next_capture > at)
        s.next_capture = at;
}

static void on_pointer(int buttons, int x, int y, rfbClientPtr cl)
{
    (void)cl;
    if (s.set.view_only)
        return;
    uint64_t now = mono_ms();
    s.pointers++;
    input_pointer(buttons, x, y, now);
    wake_capture(now);
}

static void on_key(rfbBool down, rfbKeySym key, rfbClientPtr cl)
{
    (void)cl;
    if (s.set.view_only)
        return;
    uint64_t now = mono_ms();
    s.keys++;
    input_key(down, key, now);
    wake_capture(now);
}

/* ---- capture ---- */

/* returns 1 if the screen changed, 0 if not, -1 if it could not be seen */
static int capture(void)
{
    uint64_t start = mono_ms();
    s.last_capture = start;
    in_capture = 1;
    arm(capture_limit_s);
    int ok = s.capture_open || (s.capture_open = cap_open(s.half));
    if (ok)
        ok = cap_frame(s.frame);
    disarm();
    in_capture = 0;
    if (!ok) {
        s.next_capture = start + RETRY_INTERVAL_MS;
        return -1;
    }
    s.captures++;
    s.rendered_at = start;
    screen_sample(s.frame, (size_t)s.width * 4, s.width, s.height, 4, &s.black_ref);

    int black = screen_is_black(s.frame, s.width, s.height);
    struct rect rects[MAX_RECTS];
    int n;
    if (!s.have_frame) {
        memcpy(s.fb, s.frame, (size_t)s.width * s.height * 4);
        rects[0] = (struct rect){ 0, 0, s.width, s.height };
        n = 1;
        s.have_frame = 1;
    } else {
        n = screen_update(s.frame, s.fb, s.width, s.height, rects, MAX_RECTS);
    }
    for (int i = 0; i < n; i++)
        rfbMarkRectAsModified(s.screen, rects[i].x, rects[i].y,
                              rects[i].x + rects[i].w, rects[i].y + rects[i].h);
    s.capture_ms += mono_ms() - start;

    if (n) {
        s.changes++;
        s.still_since = s.changed_at = start;
        s.interval = frame_interval();
    } else if (start - s.still_since >= 1000 && s.interval < IDLE_INTERVAL_MS) {
        s.still_since = start;     /* a second without changes: halve the rate */
        s.interval *= 2;
        if (s.interval > IDLE_INTERVAL_MS)
            s.interval = IDLE_INTERVAL_MS;
    }
    if (black) {
        s.blacks++;
        s.interval = BLACK_INTERVAL_MS;
    }
    s.next_capture = start + s.interval;
    if (s.lossy && !sraRgnEmpty(s.lossy)) {   /* refinement is waiting */
        uint64_t at = s.changed_at + refine_delay();
        if (at < start + frame_interval())
            at = start + frame_interval();
        if (at < s.next_capture)
            s.next_capture = at;
    }
    return n > 0;
}

/* ---- sending ---- */

/* bytes written to the socket that the other side has not taken yet */
static int backlog(int fd)
{
    int n = 0;
#if defined(SO_NWRITE)
    socklen_t len = sizeof n;
    if (getsockopt(fd, SOL_SOCKET, SO_NWRITE, &n, &len))
        return 0;
#elif defined(SIOCOUTQ)
    if (ioctl(fd, SIOCOUTQ, &n))
        return 0;
#endif
    return n;
}

static int congested(void)
{
    return s.client &&
           backlog(s.client->sock) > (flow_fenced() ? BACKLOG_FENCED : BACKLOG_MAX);
}

/* Handles the messages that do not change how an update is being encoded.
 * Returns 0 when another kind is next: it has to wait for the end. */
static int serve_input(rfbClientPtr cl)
{
    for (int i = 0; i < 64 && cl->sock != RFB_INVALID_SOCKET; i++) {
        unsigned char type = 0;
        ssize_t n = recv(cl->sock, &type, 1, MSG_PEEK | MSG_DONTWAIT);
        if (n < 0)
            return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
        if (n > 0 && type == FLOW_FENCE_MESSAGE) {
            /* an answer to one of ours; a request would need a reply, which
             * cannot go out in the middle of an update */
            unsigned char head[5] = { 0 };
            if (recv(cl->sock, head, sizeof head, MSG_PEEK | MSG_DONTWAIT) < 5 ||
                head[4] & 0x80)
                return 0;
        } else if (n > 0 && type != rfbFramebufferUpdateRequest && type != rfbKeyEvent &&
                   type != rfbPointerEvent) {
            return 0;
        }
        rfbProcessClientMessage(cl);      /* also notices a closed connection */
    }
    return 1;
}

/* Called by the library around its writes during an update. */
static int write_hook(rfbClientPtr cl, int blocked)
{
    static int inside;
    if (stop)
        return -1;
    if (inside)
        return 0;
    inside = 1;
    int watch = serve_input(cl), rc = 0;
    input_tick(mono_ms());
    if (blocked && cl->sock != RFB_INVALID_SOCKET) {
        uint64_t start = mono_ms();
        arm(20);
        while (cl->sock != RFB_INVALID_SOCKET) {
            fd_set readable, writable;
            FD_ZERO(&readable);
            FD_ZERO(&writable);
            FD_SET(cl->sock, &writable);
            if (watch)
                FD_SET(cl->sock, &readable);
            int ms = input_tick(mono_ms());
            if (ms < 0 || ms > 100)
                ms = 100;
            struct timeval tv = { 0, (ms ? ms : 1) * 1000 };
            int n = select(cl->sock + 1, &readable, &writable, NULL, &tv);
            if (stop || (n < 0 && errno != EINTR) || mono_ms() - start > SEND_TIMEOUT_MS) {
                rc = -1;
                break;
            }
            if (n <= 0)
                continue;
            int room = FD_ISSET(cl->sock, &writable);
            if (watch && FD_ISSET(cl->sock, &readable))
                watch = serve_input(cl);
            if (room)
                break;
        }
        s.blocked_ms += mono_ms() - start;
    }
    inside = 0;
    return rc;
}

/* One update, keeping track of which parts the viewer has with losses. */
static void send_update(void)
{
    rfbClientPtr cl = s.client;
    limit_encoding(cl);
    refine(mono_ms());

    sraRegionPtr continuous = flow_continuous();
    if (continuous)
        sraRgnOr(cl->requestedRegion, continuous);

    sraRegionPtr sending = sraRgnCreateRgn(cl->modifiedRegion);
    sraRgnAnd(sending, cl->requestedRegion);
    sraRgnSubtract(s.lossy, sending);
    sraRgnDestroy(sending);

    int quality = cl->turboQualityLevel;
    if (s.lossless) {
        cl->turboQualityLevel = -1;
        s.refines++;
    }
    int before = rfbStatGetSentBytes(cl);
    uint64_t start = mono_ms(), blocked = s.blocked_ms;
    arm(20);
    rfbWriteHook = write_hook;
    rfbJpegHook = jpeg_sent;
    rfbUpdateClient(cl);
    rfbWriteHook = NULL;
    disarm();
    cl->turboQualityLevel = quality;

    int bytes = rfbStatGetSentBytes(cl) - before;
    if (bytes > 0 && cl->sock != RFB_INVALID_SOCKET) {
        s.updates++;
        s.update_bytes += bytes;
        s.encode_ms += mono_ms() - start - (s.blocked_ms - blocked);
        flow_update_sent(cl, bytes, mono_ms());
        if (!video_now(mono_ms()))
            status_codec(cl->preferredEncoding == rfbEncodingTight ? "tight" : "other");
    }
}

/* ---- video ---- */

static void close_video(void)
{
    if (s.video)
        video_close();
    set_motion(0);
    s.video = s.run = s.correction = 0;
}

/* back to the software encoders: everything is sent again */
static void leave_video(void)
{
    close_video();
    s.have_frame = 0;
    sraRgnMakeEmpty(s.lossy);
}

static void video_failed(uint64_t now)
{
    fputs("hardware video is not available now: software encoding for a while\n", stderr);
    leave_video();
    s.video_retry_at = now + VIDEO_RETRY_MS;
    s.next_capture = now;
}

static void put16be(unsigned char *p, unsigned v)
{
    p[0] = v >> 8;
    p[1] = v;
}

static void put32be(unsigned char *p, uint32_t v)
{
    put16be(p, v >> 16);
    put16be(p + 2, v);
}

/* One FramebufferUpdate with the whole screen in the Open H.264 encoding:
 * length, flags, Annex B data. A frame that was encoded is always sent. */
static void send_video(const struct video_out *out)
{
    rfbClientPtr cl = s.client;
    unsigned char head[24] = { rfbFramebufferUpdate };
    put16be(head + 2, 1);
    put16be(head + 8, s.width);
    put16be(head + 10, s.height);
    put32be(head + 12, 50);
    put32be(head + 16, out->len);
    put32be(head + 20, s.reset_stream ? 1 : 0);
    s.reset_stream = 0;
    /* before writing: the next request may be read while this goes out */
    sraRgnMakeEmpty(cl->requestedRegion);
    sraRgnMakeEmpty(cl->modifiedRegion);

    uint64_t start = mono_us();
    arm(20);
    rfbWriteHook = write_hook;
    int ok = rfbWriteExact(cl, (char *)head, sizeof head) > 0 &&
             rfbWriteExact(cl, (const char *)out->data, (int)out->len) > 0;
    rfbWriteHook = NULL;
    disarm();
    if (!ok) {
        rfbCloseClient(cl);
        return;
    }
    if (s.moving) {
        measure(&s.prof.write, mono_us() - start);
        s.prof.sent++;
        if (s.prof.last_sent)
            measure(&s.prof.gap, start - s.prof.last_sent);
        s.prof.last_sent = start;
    }
    int bytes = (int)(sizeof head + out->len);
    s.updates++;
    s.update_bytes += bytes;
    s.video_frames++;
    s.video_bytes += bytes;
    sraRegionPtr all = sraRgnCreateRect(0, 0, s.width, s.height);
    sraRgnOr(s.lossy, all);                   /* to be made exact when still */
    sraRgnDestroy(all);
    flow_update_sent(cl, bytes, mono_ms());
    status_codec("h264");
}

static int encode(int source, int max_black, struct video_out *out)
{
    uint64_t start = mono_us();
    in_capture = 1;
    arm(capture_limit_s);
    int rc = video_frame(source, max_black, out);
    disarm();
    in_capture = 0;
    uint64_t took = mono_us() - start;
    if (rc == 1)
        s.video_us += took;
    if (s.moving) {
        if (source == CAP_FB && max_black >= 0) {
            s.prof.polls++;
            s.prof.same += rc == 0;
            measure(&s.prof.hash, out->hash_us);
        }
        if (rc == 1)
            measure(&s.prof.encode, took > out->hash_us ? took - out->hash_us : 0);
    }
    return rc;
}

static int bitrate(void)
{
    int base = s.set.quality >= QUALITY_SHARP ? 4000000 :
               s.set.quality <= QUALITY_FAST ? 1000000 : 2000000;
    return video_bitrate(base, s.width, s.height);
}

/* One step of a video session. In motion the framebuffer goes straight to the
 * encoder; a render capture, compared as usual, finds changes on a still screen
 * and puts right what the framebuffer showed late. Returns 0 if the encoder
 * failed. */
static int video_step(uint64_t now)
{
    struct video_out out;
    if (s.key_wanted) {                       /* a new session has a new key frame */
        s.key_wanted = 0;
        if (s.video && !s.reset_stream)
            close_video();
    }
    if (!s.video) {
        if (!s.capture_open && !(s.capture_open = cap_open(s.half))) {
            s.next_capture = now + RETRY_INTERVAL_MS;
            return 1;
        }
        in_capture = 1;
        arm(capture_limit_s);
        int opened = video_open(s.width, s.height, bitrate(), s.set.fps);
        disarm();
        in_capture = 0;
        if (!opened)
            return 0;
        s.video = s.reset_stream = 1;
    }
    int quiet = 0, check = 0, doubt = 0;
    if (s.moving && !s.reset_stream) {
        s.prof.turns++;
        /* while the user is at it the motion needs no proof */
        check = now - s.checked_at >= MOTION_CHECK_MS && now - s.input_at >= INPUT_RECENT_MS;
        /* with black on the screen, the framebuffer could be hiding something
         * behind black that was there before */
        doubt = !check && s.black_ref > BLACK_MARGIN &&
                now - s.rendered_at >= BLACK_RECHECK_MS;
        if (!check && !doubt) {
            int rc = encode(CAP_FB, s.black_ref + BLACK_MARGIN, &out);
            if (rc == -1)
                return 0;
            s.last_capture = now;
            s.next_capture = now + (rc ? frame_interval() : MOTION_POLL_MS);
            if (rc == 1) {
                s.quiet_since = s.changed_at = now;
                s.stint++;
                s.correction = 1;
                s.video_fb_frames++;
                s.black_strikes = 0;
                if (out.black < s.black_ref)
                    s.black_ref = out.black;
                send_video(&out);
                return 1;
            }
            if (rc == -3) {
                doubt = 1;              /* not sent: ask the render server */
                s.prof.doubts++;
            } else {
                if (rc == -2)
                    s.no_fb = 1;
                else if (now - s.quiet_since < QUIET_MS)
                    return 1;
                quiet = 1;
            }
        }
    }

    uint64_t render_start = mono_us();
    int changed = capture();
    if (changed < 0)
        return 1;
    if (!changed && !s.reset_stream && !s.correction && !doubt) {
        s.run = 0;
        if (check)
            set_motion(0);
        send_update();                        /* the lossless refinement, if due */
        return 1;
    }
    int rc = encode(CAP_RENDER, 0, &out);
    if (rc != 1)
        return 0;
    send_video(&out);
    s.correction = 0;
    if (quiet || check)
        measure(quiet ? &s.prof.quiet : &s.prof.check, mono_us() - render_start);
    else if (s.prof.periods && changed)
        measure(&s.prof.outside, mono_us() - render_start);
    if (doubt) {
        /* The render has just shown what is there: does the framebuffer, looked
         * at again, still have more black than that? */
        int look = encode(CAP_FB, -1, &out);
        if (look == -1)
            return 0;
        s.quiet_since = s.changed_at = now;
        if (look != -3 || out.black <= s.black_ref + BLACK_MARGIN) {
            s.black_strikes = 0;
        } else if (++s.black_strikes >= 2) {
            /* twice, so not a screen that changed between the two looks; one
             * strike is left, to give up at once if it is so again */
            s.black_strikes = 1;
            s.prof.blind++;
            s.fb_paused_until = now + BLIND_PAUSE_MS;
            set_motion(0);
            s.run = 0;
        }
    } else if (quiet) {
        /* a framebuffer that never shows what renders do is left alone */
        if (s.stint || !changed)
            s.strikes = 0;
        else if (++s.strikes >= 3) {
            s.strikes = 0;
            s.fb_paused_until = now + FB_PAUSE_MS;
        }
        set_motion(0);
        s.run = changed;
    } else if (check) {
        set_motion(changed);
        s.checked_at = now;
        s.correction = changed;
    } else {
        s.run = changed ? s.run + 1 : 0;
        /* only with input: a blinking cursor is not motion */
        int resumed = s.motion_ended && now - s.motion_ended < REENTER_MS &&
                      now - s.input_at < INPUT_RECENT_MS;
        if (s.run >= (resumed ? 1 : 2) && !s.no_fb && now >= s.fb_paused_until) {
            set_motion(1);
            s.stint = 0;
            s.quiet_since = s.checked_at = now;
        }
    }
    if (s.moving)
        s.next_capture = now + frame_interval();
    return 1;
}

/* ---- loop ---- */

static void reap(void)
{
    if (s.client && s.client->sock == RFB_INVALID_SOCKET)
        rfbClientConnectionGone(s.client);
}

static int wanted(void)
{
    return s.client && s.client->state == RFB_NORMAL &&
           (flow_continuous() || !sraRgnEmpty(s.client->requestedRegion));
}

/* input or changes lately: worth keeping the link awake */
static int active(uint64_t now)
{
    return now - s.changed_at < ACTIVE_MS;
}

static void serve(void)
{
    while (!stop && !reload) {
        if (config_path && changes_pending()) {
            reload = 1;
            break;
        }
        uint64_t now = mono_ms();
        int wait = MAX_WAIT_MS;
        if (s.client) {
            int t = input_tick(now);
            if (t >= 0 && t < wait)
                wait = t;
            if (wanted()) {
                t = s.next_capture > now ? (int)(s.next_capture - now) : 0;
                if (!t && congested())
                    t = 5;           /* the last update is still going out */
                else if (!t && !flow_window_open(now))
                    t = 20;          /* its fence will wake us sooner */
                if (t < wait)
                    wait = t;
            }
            if (s.client->state == RFB_NORMAL) {
                t = flow_next(now, active(now));
                if (t >= 0 && t < wait)
                    wait = t ? t : 1;
            }
            arm(handshake_ms / 1000 + 1);
        }

        /* take everything the client sent before spending time on a capture */
        uint64_t asleep = mono_us();
        int n = rfbCheckFds(s.screen, wait * 1000L);
        uint64_t slept = mono_us() - asleep;
        if (s.moving && slept > (uint64_t)wait * 1000)
            measure(&s.prof.oversleep, slept - (uint64_t)wait * 1000);
        reap();
        for (int i = 0; i < 200 && n > 0 && !stop && !reload; i++) {
            n = rfbCheckFds(s.screen, 0);
            reap();
        }
        disarm();
        if (!s.client)
            continue;

        now = mono_ms();
        input_tick(now);
        if (s.client->state != RFB_NORMAL) {
            if (now - s.connected_at > (uint64_t)handshake_ms) {
                fputs("handshake timed out\n", stderr);
                rfbCloseClient(s.client);
                reap();
            }
            continue;
        }
        if (!s.authenticated) {
            s.authenticated = 1;
            fputs("client authenticated\n", stderr);
            power_hold(1);
            report("connected", "ok");
        }
        flow_poll(s.client, now, active(now), !congested());
        reap();
        if (!wanted())
            continue;
        if (now < s.next_capture)
            continue;              /* updates leave at the capture rate */
        int full = congested(), closed = !flow_window_open(now);
        if (full || closed) {
            if (!s.gate_since) {
                s.gate_since = mono_us();
                s.gate_window = !full;
            }
            continue;
        }
        if (s.gate_since && s.moving)
            measure(s.gate_window ? &s.prof.window : &s.prof.backlog,
                    mono_us() - s.gate_since);
        s.gate_since = 0;
        if (video_now(now)) {
            if (!video_step(now))
                video_failed(now);
        } else {
            if (s.video)
                leave_video();
            capture();
            if (s.have_frame)
                send_update();
        }
        reap();
    }
}

/* ---- server ---- */

static void stop_server(void)
{
    input_release_all();
    if (s.client) {
        rfbCloseClient(s.client);
        reap();
    }
    if (s.screen) {
        rfbShutdownServer(s.screen, TRUE);
        rfbScreenCleanup(s.screen);
        s.screen = NULL;
    }
    free(s.fb);
    free(s.frame);
    s.fb = s.frame = NULL;
    if (s.lossy)
        sraRgnDestroy(s.lossy);
    s.lossy = NULL;
}

static int start_server(void)
{
    if (!s.set.view_only && !s.injecting) {
        if (!inj_init()) {
            fputs("input injection is not available (try --view-only)\n", stderr);
            report("error", "no-input");
            return 0;
        }
        s.injecting = 1;
        if (!inj_keyboard(s.keyboard, 0)) {
            fprintf(stderr, "keyboard method %s is not available\n", s.keyboard);
            report("error", "no-keyboard");
            return 0;
        }
    }
    s.half = half_size(&s.set, s.dev_width, s.dev_height);
    s.width = s.half ? s.dev_width / 2 : s.dev_width;
    s.height = s.half ? s.dev_height / 2 : s.dev_height;
    size_t bytes = (size_t)s.width * s.height * 4;
    s.fb = calloc(1, bytes);
    s.frame = malloc(bytes);
    s.screen = rfbGetScreen(NULL, NULL, s.width, s.height, 8, 3, 4);
    if (!s.fb || !s.frame || !s.screen) {
        fputs("out of memory\n", stderr);
        return 0;
    }
    /* Retina screens have two pixels to the point */
    int narrow = s.dev_width < s.dev_height ? s.dev_width : s.dev_height;
    int scale = narrow >= 640 && narrow != 768 ? 2 : 1;
    input_init(s.width, s.height, s.dev_width / scale, s.dev_height / scale,
               idle_release_ms);
    s.lossy = sraRgnCreate();

    rfbScreenInfoPtr sc = s.screen;
    sc->frameBuffer = (char *)s.fb;
    sc->serverFormat.depth = 24;           /* Tight needs it for TPIXEL and JPEG */
    sc->serverFormat.redShift = 16;
    sc->serverFormat.greenShift = 8;
    sc->serverFormat.blueShift = 0;
    sc->desktopName = "iVNC";
    sc->port = s.set.port;
    sc->autoPort = FALSE;
    sc->ipv6port = 0;
    sc->udpPort = 0;
    sc->httpDir = NULL;
    sc->listenInterface = htonl(s.set.lan ? INADDR_ANY : INADDR_LOOPBACK);
    sc->authPasswdData = s.password;       /* never offers "no authentication" */
    sc->passwordCheck = check_password;
    sc->newClientHook = on_new_client;
    sc->ptrAddEvent = on_pointer;
    sc->kbdAddEvent = on_key;
    sc->deferUpdateTime = 0;
    sc->deferPtrUpdateTime = 0;            /* coalescing is done in input_map.c */
    sc->maxClientWait = 5000;
    rfbMaxClientWait = 5000;
    rfbSetCursor(sc, NULL);                /* the viewer draws its own pointer */

    rfbInitServer(sc);
    if (sc->listenSock == RFB_INVALID_SOCKET) {
        fprintf(stderr, "cannot listen on port %d (is another ivncd already running?)\n",
                s.set.port);
        report("error", "port-busy");
        return 0;
    }
    fprintf(stderr, "ivncd " IVNC_VERSION ": %dx%d on %s:%d%s\n", s.width, s.height,
            s.set.lan ? "0.0.0.0" : "127.0.0.1", s.set.port,
            s.set.view_only ? ", view only" : "");
    if (s.set.lan)
        fputs("WARNING: LAN access: VNC is NOT encrypted. Screen and keystrokes can be read\n"
              "by others on the network. Prefer an SSH tunnel.\n", stderr);
    report("listening", "ok");
    return 1;
}

/* ---- keytest ---- */

/* next code point of a UTF-8 string; 0xfffd for a bad sequence */
static uint32_t utf8_next(const unsigned char **p)
{
    const unsigned char *s8 = *p;
    uint32_t c = *s8++;
    int more = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 :
               (c & 0xf8) == 0xf0 ? 3 : -1;
    if (more > 0)
        c &= 0x3f >> more;
    for (int i = 0; i < more; i++) {
        if ((*s8 & 0xc0) != 0x80) {
            more = -1;
            break;
        }
        c = c << 6 | (*s8++ & 0x3f);
    }
    *p = s8;
    return more < 0 ? 0xfffd : c;
}

/* Types a text on the device after a pause, with one keyboard method. */
static int keytest(int argc, char **argv)
{
    if (argc != 5 || strcmp(argv[2], "--method")) {
        fputs("usage: ivncd keytest --method " KEYBOARD_METHODS " TEXT\n", stderr);
        return 2;
    }
    catch_signal(SIGINT, on_stop);
    catch_signal(SIGTERM, on_stop);
    catch_signal(SIGHUP, on_stop);
    if (!inj_init()) {
        fputs("input injection is not available\n", stderr);
        return 1;
    }
    if (!inj_keyboard(argv[3], 1)) {
        fputs("unknown or unavailable keyboard method\n", stderr);
        inj_close();
        return 1;
    }
    int pause_ms = 5000;
#ifdef IVNC_TEST
    if (getenv("IVNC_KEYTEST_MS"))
        pause_ms = atoi(getenv("IVNC_KEYTEST_MS"));
#endif
    printf("typing in %d s: open Notes and tap in a note now\n", pause_ms / 1000);
    fflush(stdout);
    for (int t = 0; t < pause_ms && !stop; t += 100)
        usleep(100 * 1000);

    input_init(320, 480, 320, 480, idle_release_ms);
    const unsigned char *p = (const unsigned char *)argv[4];
    int sent = 0;
    while (*p && !stop) {
        uint32_t c = utf8_next(&p);
        uint32_t key = c == '\n' ? 0xff0d : c == '\t' ? 0xff09 :
                       c < 0x100 ? c : 0x01000000u | c;
        input_key(1, key, mono_ms());
        input_key(0, key, mono_ms());
        sent++;
        usleep(80 * 1000);
    }
    input_release_all();
    inj_close();
    printf("done: %d characters handed to method %s. Did they appear?\n", sent, argv[3]);
    if (strncmp(argv[3], "gs", 2))
        puts("(HID methods can only type ASCII and Latin-1 letters)");
    return 0;
}

static int usage(void)
{
    fputs("usage: ivncd [--config FILE] [-p port] [-f fps] [-s 1|0.5] [--view-only] [--lan]\n"
          "             [--network auto|fast|slow] [--passwd-file FILE]\n"
          "       ivncd passwd [--stdin] [--passwd-file FILE]\n"
          "       ivncd keytest --method METHOD TEXT\n"
          "  listens on 127.0.0.1 only, unless --lan (or AllowLAN) is given\n"
          "  -p  TCP port (default 5900)\n"
          "  -f  captures per second, 1..30 (default 20; software encoding up to 20)\n"
          "  --no-status  do not write the state file of the settings panel\n"
          "  --h264  auto|off: the hardware encoder, for viewers that take H.264\n"
          "  --network  auto|fast|slow: updates in flight, by the round trip (default),\n"
          "      or for low latency, or for smoothness on slow links\n"
          "  -s  0.5 halves width and height (the default on screens with more pixels\n"
          "      than 1024x768)\n"
          "  --keyboard  " KEYBOARD_METHODS " (default " DEFAULT_KEYBOARD ")\n"
          "  --config  property list with Enabled, Port, FPS, Scale, ViewOnly, AllowLAN,\n"
          "            Quality, HardwareVideo, Network; the other options override it, SIGHUP or the panel's\n"
          "            notification reads it again\n", stderr);
    return 2;
}

static int integer(const char *text, int min, int max, int *out)
{
    char *end;
    long v = strtol(text, &end, 10);
    if (!*text || *end || v < min || v > max)
        return 0;
    *out = (int)v;
    return 1;
}

/* defaults, then the file, then the command line */
static struct settings load_settings(const struct settings *cli)
{
    struct settings set = settings_defaults();
    if (config_path)
        settings_from_file(&set, config_path);
    else
        set.enabled = 1;
    if (cli->port)
        set.port = cli->port;
    if (cli->fps)
        set.fps = cli->fps;
    if (cli->half >= 0)
        set.half = cli->half;
    if (cli->network >= 0)
        set.network = cli->network;
    set.view_only |= cli->view_only;
    set.lan |= cli->lan;
    return set;
}

/* SIGHUP: returns 0 when the server has to quit */
static int apply_reload(const struct settings *cli, const char *passwd_path, int *status)
{
    struct settings next = load_settings(cli);
    char password[9] = { 0 };
    if (!next.enabled) {
        fputs("disabled in the configuration\n", stderr);
        return 0;
    }
    if (!passwd_load(passwd_path, password)) {
        report("error", "no-password");
        return 0;
    }
    int restart = next.port != s.set.port || next.lan != s.set.lan ||
                  half_size(&next, s.dev_width, s.dev_height) != s.half ||
                  next.view_only != s.set.view_only ||
                  strcmp(password, s.password);
    if (restart)
        stop_server();
    if (next.quality != s.set.quality || next.fps != s.set.fps)
        close_video();                        /* a new bit rate or frame rate */
    s.set = next;
    flow_set_network(s.set.network);
    s.interval = frame_interval();
    memcpy(s.password, password, sizeof s.password);
    memset(password, 0, sizeof password);
    fputs("configuration read again\n", stderr);
    if (restart && !start_server()) {
        *status = 1;
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    struct settings cli = { .half = -1, .network = -1 };   /* what the command line sets */
    int set_password = 0, from_stdin = 0, status = 0, no_status = 0;
    const char *passwd_path = NULL;
    char default_path[1024];

    if (argc > 1 && !strcmp(argv[1], "keytest"))
        return keytest(argc, argv);
    s.keyboard = DEFAULT_KEYBOARD;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (i == 1 && !strcmp(a, "passwd")) {
            set_password = 1;
        } else if (set_password && !strcmp(a, "--stdin")) {
            from_stdin = 1;
        } else if (!strcmp(a, "-p") && v && integer(v, 1, 65535, &cli.port)) {
            i++;
        } else if (!strcmp(a, "-f") && v && integer(v, 1, MAX_FPS, &cli.fps)) {
            i++;
        } else if (!strcmp(a, "-s") && v && (!strcmp(v, "1") || !strcmp(v, "0.5"))) {
            cli.half = v[0] == '0';
            i++;
        } else if (!strcmp(a, "--h264") && v && (!strcmp(v, "auto") || !strcmp(v, "off"))) {
            s.no_h264 = v[0] == 'o';
            i++;
        } else if (!strcmp(a, "--network") && v && (!strcmp(v, "auto") ||
                   !strcmp(v, "fast") || !strcmp(v, "slow"))) {
            cli.network = v[0] == 'a' ? FLOW_AUTO : v[0] == 'f' ? FLOW_FAST : FLOW_SLOW;
            i++;
        } else if (!strcmp(a, "--keyboard") && v) {
            s.keyboard = v;
            i++;
        } else if (!strcmp(a, "--no-status")) {
            no_status = 1;        /* for tests beside an installed server */
        } else if (!strcmp(a, "--view-only")) {
            cli.view_only = 1;
        } else if (!strcmp(a, "--lan")) {
            cli.lan = 1;
        } else if (!strcmp(a, "--config") && v) {
            config_path = v;
            i++;
        } else if (!strcmp(a, "--passwd-file") && v) {
            passwd_path = v;
            i++;
        } else if (!strcmp(a, "--version")) {
            puts("ivncd " IVNC_VERSION);
            return 0;
        } else {
            return usage();
        }
    }
    umask(077);
    if (!set_password) {
        /* a SIGHUP sent while starting must not kill the process */
        signal(SIGHUP, SIG_IGN);
        s.set = load_settings(&cli);
        char folder[1000];
        if (config_path && !no_status && mobile_folder(folder, sizeof folder))
            status_init(folder);
        if (!s.set.enabled) {
            fputs("disabled in the configuration\n", stderr);
            status_end();           /* what a crash may have left */
            return 0;
        }
    }
    if (!passwd_path) {
        if (!passwd_default_path(default_path, sizeof default_path))
            return 1;
        passwd_path = default_path;
    }
    if (set_password)
        return passwd_set(passwd_path, from_stdin);
    if (!passwd_load(passwd_path, s.password)) {
        report("error", "no-password");
        /* for launchd there is nothing to retry until the panel changes it */
        return config_path ? 0 : 1;
    }

#ifdef IVNC_TEST
    const char *e;
    if ((e = getenv("IVNC_IDLE_MS")))
        idle_release_ms = atoi(e);
    if ((e = getenv("IVNC_LOCK_MS")))
        lock_step_ms = atoi(e);
    if ((e = getenv("IVNC_CAPTURE_S")))
        capture_limit_s = atoi(e);
    if ((e = getenv("IVNC_HANDSHAKE_MS")))
        handshake_ms = atoi(e);
#endif

    rfbLog = quiet_log;
    rfbErr = quiet_log;
    flow_register();
    flow_set_network(s.set.network);

    if (!cap_init(&s.dev_width, &s.dev_height)) {
        fputs("screen capture is not available\n", stderr);
        report("error", "no-capture");
        return 1;
    }

    catch_signal(SIGINT, on_stop);
    catch_signal(SIGTERM, on_stop);
    catch_signal(SIGHUP, config_path ? on_reload : on_stop);
    catch_signal(SIGQUIT, on_stop);
    catch_signal(SIGALRM, on_alarm);
    signal(SIGPIPE, SIG_IGN);

    if (config_path)
        changes_watch();
    if (!start_server()) {
        status = 1;
    } else {
        while (!stop) {
            serve();
            if (stop)
                break;
            reload = 0;
            if (!apply_reload(&cli, passwd_path, &status))
                break;
        }
    }

    stop_server();
    if (s.injecting)
        inj_close();
    memset(s.password, 0, sizeof s.password);
    status_end();
    fputs("stopped\n", stderr);
    return status;
}
