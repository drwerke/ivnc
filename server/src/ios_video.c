/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The hardware H.264 encoder, through the private VideoToolbox of iOS 6. The
 * screen surface is handed to it as it is, or turned and scaled by the hardware
 * scaler first: no copy by the CPU. The
 * declarations are written from the names and observed behaviour; everything is
 * looked up at run time, so nothing of this is loaded unless it is used. */
#include "annexb.h"
#include "backend.h"
#include "ios_video.h"
#include "video_params.h"

#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <arm_neon.h>

#define FW_VIDEOTOOLBOX "/System/Library/PrivateFrameworks/VideoToolbox.framework/VideoToolbox"
#define FW_COREMEDIA "/System/Library/Frameworks/CoreMedia.framework/CoreMedia"
#define FW_COREVIDEO "/System/Library/Frameworks/CoreVideo.framework/CoreVideo"

/* a scaled copy is cached memory: it can be looked at more closely */
enum { SAMPLE_ROWS = 4, SCALED_SAMPLE_ROWS = 2, WRAPPED = 4 };

typedef void *SessionRef;
typedef void (*OutputCallback)(void *, void *, OSStatus, uint32_t, CMSampleBufferRef);

static struct {
    OSStatus (*Create)(CFAllocatorRef, int32_t, int32_t, uint32_t, CFDictionaryRef,
                       CFDictionaryRef, CFAllocatorRef, OutputCallback, void *, SessionRef *);
    OSStatus (*Encode)(SessionRef, CVImageBufferRef, CMTime, CMTime, CFDictionaryRef,
                       void *, uint32_t *);
    OSStatus (*Complete)(SessionRef, CMTime);
    void (*Invalidate)(SessionRef);
    OSStatus (*Set)(SessionRef, CFStringRef, CFTypeRef);
    CVReturn (*Wrap)(CFAllocatorRef, SurfaceRef, CFDictionaryRef, CVPixelBufferRef *);
    CFArrayRef (*Attachments)(CMSampleBufferRef, Boolean);
    CMFormatDescriptionRef (*Format)(CMSampleBufferRef);
    CFPropertyListRef (*Extension)(CMFormatDescriptionRef, CFStringRef);
    CMBlockBufferRef (*Data)(CMSampleBufferRef);
    size_t (*DataLength)(CMBlockBufferRef);
    OSStatus (*CopyData)(CMBlockBufferRef, size_t, size_t, void *);
    const CFStringRef *NotSync;
    int loaded;
} vt;

static SessionRef session;
static unsigned char *output, *sample;
static size_t room;
static struct { int key, length_size, failed; long len; } result;
static int width, height, frames;
static uint64_t started, fb_hash;
static int fb_hash_known;
static FramebufferRef framebuffer;
static int layer = -1;
static struct { SurfaceRef surface; CVPixelBufferRef buffer; } wrapped[WRAPPED];
static int next_wrapped;

static int load(void)
{
    if (vt.loaded)
        return 1;
#define SYM(field, framework, name) \
    if (!(vt.field = load_sym(framework, name))) return 0
    SYM(Create, FW_VIDEOTOOLBOX, "VTCompressionSessionCreate");
    SYM(Encode, FW_VIDEOTOOLBOX, "VTCompressionSessionEncodeFrame");
    SYM(Complete, FW_VIDEOTOOLBOX, "VTCompressionSessionCompleteFrames");
    SYM(Set, FW_VIDEOTOOLBOX, "VTSessionSetProperty");
    SYM(Wrap, FW_COREVIDEO, "CVPixelBufferCreateWithIOSurface");
    SYM(Attachments, FW_COREMEDIA, "CMSampleBufferGetSampleAttachmentsArray");
    SYM(Format, FW_COREMEDIA, "CMSampleBufferGetFormatDescription");
    SYM(Extension, FW_COREMEDIA, "CMFormatDescriptionGetExtension");
    SYM(Data, FW_COREMEDIA, "CMSampleBufferGetDataBuffer");
    SYM(DataLength, FW_COREMEDIA, "CMBlockBufferGetDataLength");
    SYM(CopyData, FW_COREMEDIA, "CMBlockBufferCopyDataBytes");
    SYM(NotSync, FW_COREMEDIA, "kCMSampleAttachmentKey_NotSync");
#undef SYM
    vt.Invalidate = find_sym(FW_VIDEOTOOLBOX, "VTCompressionSessionInvalidate");
    vt.loaded = 1;
    return 1;
}

/* called by the encoder before CompleteFrames returns */
static void encoded(void *context, void *frame, OSStatus status, uint32_t flags,
                    CMSampleBufferRef buffer)
{
    (void)context;
    (void)frame;
    (void)flags;
    if (status || !buffer)
        return;                              /* nothing came out */
    result.failed = 1;
    CFArrayRef list = vt.Attachments(buffer, false);
    int key = !list || !CFArrayGetCount(list) ||
              !CFDictionaryContainsKey(CFArrayGetValueAtIndex(list, 0), *vt.NotSync);
    long at = 0;
    if (key) {
        CFDictionaryRef atoms = vt.Extension(vt.Format(buffer),
                                             CFSTR("SampleDescriptionExtensionAtoms"));
        CFDataRef avcc = atoms ? CFDictionaryGetValue(atoms, CFSTR("avcC")) : NULL;
        if (!avcc)
            return;
        at = annexb_headers(CFDataGetBytePtr(avcc), CFDataGetLength(avcc),
                            &result.length_size, output, room);
        if (at < 0)
            return;
    }
    CMBlockBufferRef data = vt.Data(buffer);
    size_t len = data ? vt.DataLength(data) : 0;
    if (!len || len > room || vt.CopyData(data, 0, len, sample))
        return;
    long body = annexb_frame(sample, len, result.length_size, output + at, room - at);
    if (body < 0)
        return;
    result.key = key;
    result.len = at + body;
    result.failed = 0;
}

static void set_number(const char *name, int value)
{
    CFStringRef key = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &value);
    OSStatus status = vt.Set(session, key, number);
    if (status)
        fprintf(stderr, "encoder property %s: %d\n", name, (int)status);
    CFRelease(number);
    CFRelease(key);
}

static void set_value(const char *name, CFTypeRef value)
{
    CFStringRef key = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
    OSStatus status = vt.Set(session, key, value);
    if (status)
        fprintf(stderr, "encoder property %s: %d\n", name, (int)status);
    CFRelease(key);
}

int video_open(int w, int h, int bitrate, int fps)
{
    video_close();
    if (!load())
        return 0;
    if (video_room(w, h) > room) {
        free(output);
        free(sample);
        room = video_room(w, h);
        output = malloc(room);
        sample = malloc(room);
    }
    if (!output || !sample) {
        room = 0;
        return 0;
    }
    OSStatus status = vt.Create(NULL, w, h, 'avc1', NULL, NULL, NULL, encoded, NULL, &session);
    if (status || !session) {
        fprintf(stderr, "VTCompressionSessionCreate: %d\n", (int)status);
        session = NULL;
        return 0;
    }
    set_value("AllowFrameReordering", kCFBooleanFalse);
    set_number("AverageBitRate", bitrate);
    set_number("ExpectedFrameRate", fps);    /* refused is only reported */
    set_number("MaxKeyFrameInterval", 300);
    CFStringRef level = CFStringCreateWithCString(NULL, video_level(w, h, fps),
                                                  kCFStringEncodingUTF8);
    set_value("ProfileLevel", level);
    CFRelease(level);
    width = w;
    height = h;
    frames = fb_hash_known = 0;
    result.length_size = 4;
    started = mono_ms();
    return 1;
}

/* a pixel buffer over a surface; the few surfaces in use are remembered */
static CVPixelBufferRef wrap(SurfaceRef s)
{
    for (int i = 0; i < WRAPPED; i++)
        if (wrapped[i].surface == s)
            return wrapped[i].buffer;
    int i = next_wrapped;
    next_wrapped = (next_wrapped + 1) % WRAPPED;
    if (wrapped[i].buffer)
        CFRelease(wrapped[i].buffer);
    wrapped[i].surface = NULL;
    wrapped[i].buffer = NULL;
    if (vt.Wrap(NULL, s, NULL, &wrapped[i].buffer) || !wrapped[i].buffer)
        return NULL;
    wrapped[i].surface = s;
    return wrapped[i].buffer;
}

/* the surface the framebuffer shows now, if it can be used */
static SurfaceRef shown(void)
{
    if (!framebuffer)
        framebuffer = open_framebuffer();
    SurfaceRef s = NULL;
    for (int i = 0; framebuffer && !s && i < 4; i++) {
        s = framebuffer_layer(framebuffer, layer >= 0 ? layer : i, NULL);
        if (s && layer < 0)
            layer = i;
        else if (!s && layer >= 0)
            break;
    }
    int w = width, h = height;
    ios_transformed(&w, &h);
    if (!s || (int)surf.GetWidth(s) != w || (int)surf.GetHeight(s) != h ||
        surf.GetBytesPerElement(s) != 4)
        return NULL;
    return s;
}

/* A hash of every few rows, 16 bytes at a time: the framebuffer is not cached
 * and reading it all would cost as much as a copy. What it misses, the render
 * capture that follows a quiet moment finds. */
static uint64_t sample_hash(const unsigned char *base, size_t stride, int step)
{
    uint32x4_t acc = vdupq_n_u32(1);
    for (int y = 0; y < height; y += step) {
        const uint32_t *row = (const uint32_t *)(base + y * stride);
        for (int x = 0; x + 4 <= width; x += 4)
            acc = vaddq_u32(vmulq_n_u32(acc, 31), vld1q_u32(row + x));
    }
    uint32x2_t low = vget_low_u32(acc), high = vget_high_u32(acc);
    return ((uint64_t)(vget_lane_u32(low, 0) ^ vget_lane_u32(high, 1) * 2654435761u) << 32) |
           (vget_lane_u32(low, 1) ^ vget_lane_u32(high, 0) * 40503u);
}

int video_frame(int source, struct video_out *out)
{
    out->hash_us = 0;
    uint32_t hash_us = 0;
    if (!session)
        return -1;
    SurfaceRef s;
    if (source == CAP_FB) {
        if (!(s = shown()))
            return -2;
        uint64_t looked = mono_us();
        int w, h, step = SAMPLE_ROWS;
        if (ios_transformed(&w, &h)) {
            /* The scaler reads the framebuffer much faster than the CPU can, so
             * the change is looked for in what it wrote. */
            if (!(s = ios_transform(s)))
                return -1;
            step = SCALED_SAMPLE_ROWS;
        }
        if (surf.Lock(s, LOCK_READONLY, NULL))
            return -2;
        const unsigned char *base = surf.GetBaseAddress(s);
        uint64_t hash = base ? sample_hash(base, surf.GetBytesPerRow(s), step) : 0;
        surf.Unlock(s, LOCK_READONLY, NULL);
        out->hash_us = hash_us = (uint32_t)(mono_us() - looked);
        if (fb_hash_known && hash == fb_hash)
            return 0;
        fb_hash = hash;
        fb_hash_known = 1;
    } else {
        if (!(s = ios_render_surface()))
            return -1;
        fb_hash_known = 0;                   /* the next look at it is a new one */
    }
    CVPixelBufferRef buffer = wrap(s);
    if (!buffer)
        return -1;
    /* presentation times have to grow */
    CMTime at = { .value = (int64_t)(mono_ms() - started) * 100 + frames, .timescale = 100000,
                  .flags = kCMTimeFlags_Valid };
    CMTime none = { 0 };
    result.len = 0;
    result.failed = 0;
    OSStatus status = vt.Encode(session, buffer, at, none, NULL, NULL, NULL);
    if (!status)
        status = vt.Complete(session, none);
    if (status || result.failed || !result.len) {
        fprintf(stderr, "video encoder: status %d, %s\n", (int)status,
                result.failed ? "unusable output" : "no output");
        return -1;
    }
    frames++;
    *out = (struct video_out){ output, (size_t)result.len, result.key, hash_us };
    return 1;
}

void video_close(void)
{
    if (session) {
        if (vt.Invalidate)
            vt.Invalidate(session);
        CFRelease(session);
        session = NULL;
    }
    for (int i = 0; i < WRAPPED; i++) {
        if (wrapped[i].buffer)
            CFRelease(wrapped[i].buffer);
        wrapped[i].buffer = NULL;
        wrapped[i].surface = NULL;
    }
}
