/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Screen capture: CoreAnimation render server or framebuffer surface. */
#include "common.h"
#include "surface.h"

#include <mach/mach_host.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>
#include <zlib.h>

/* ---- info ---- */

int cmd_info(const struct options *o)
{
    int bad = 0;
    printf("uid=%d\n", (int)getuid());

    mach_port_t (*server_port)(void) =
        load_sym(FW_QUARTZCORE, "CARenderServerGetServerPort");
    if (server_port)
        printf("render server port: 0x%x\n", server_port());
    if (!load_sym(FW_QUARTZCORE, "CARenderServerRenderDisplay"))
        bad = 1;
    int (*dirty)(void *) = find_sym(FW_QUARTZCORE, "CARenderServerGetDirtyFrameCount");
    if (dirty)
        printf("dirty frame count: %d\n", dirty(NULL));
    else
        puts("dirty frame count: not available");

    static const char *const other[][2] = {
        { FW_IOKIT, "IOHIDEventSystemClientCreate" },
        { FW_IOKIT, "IOHIDEventSystemClientDispatchEvent" },
        { FW_IOKIT, "IOHIDEventCreateDigitizerEvent" },
        { FW_IOKIT, "IOHIDEventCreateDigitizerFingerEvent" },
        { FW_IOKIT, "IOHIDEventCreateKeyboardEvent" },
        { FW_IOKIT, "IOHIDEventAppendEvent" },
        { FW_IOKIT, "IOHIDEventSetIntegerValue" },
        { FW_IOKIT, "IOHIDEventSetSenderID" },
        { FW_IOKIT, "IOHIDEventSystemClientRegisterEventCallback" },
        { FW_GS, "GSSendSystemEvent" },
    };
    for (size_t i = 0; i < sizeof other / sizeof *other; i++)
        printf("symbol %s: %s\n", other[i][1],
               find_sym(other[i][0], other[i][1]) ? "present" : "MISSING");

    if (!load_surface_api())
        return EXIT_MISSING;
    int w, h;
    display_size(o, &w, &h);
    printf("display size: %dx%d\n", w, h);

    FramebufferRef fb = open_framebuffer();
    if (fb) {
        for (int layer = 0; layer < 4; layer++) {
            int kr = 0;
            SurfaceRef s = framebuffer_layer(fb, layer, &kr);
            char label[40];
            snprintf(label, sizeof label, "framebuffer layer %d", layer);
            if (s)
                describe(label, s);
            else
                printf("%s: none (0x%x)\n", label, kr);
        }
    } else {
        bad = 1;
    }
    SurfaceRef s = create_surface(w, h, 0);
    if (s) {
        describe("render surface", s);
        CFRelease(s);
    } else {
        bad = 1;
    }
    /* there is no known way to read it without UIKit/SpringBoard */
    puts("orientation: not available (surfaces are in the panel's native portrait layout)");
    return bad ? EXIT_FAIL : EXIT_OK;
}

/* ---- shot ---- */

static void to_rgb(const struct source *src, const unsigned char *in, unsigned char *rgb)
{
    size_t n = (size_t)src->width * src->height;
    for (size_t i = 0; i < n; i++, rgb += 3) {
        const unsigned char *p = in + i * src->bpp;
        if (src->bpp == 2) {
            unsigned v = p[0] | p[1] << 8;
            rgb[0] = (v >> 11) * 255 / 31;
            rgb[1] = ((v >> 5) & 63) * 255 / 63;
            rgb[2] = (v & 31) * 255 / 31;
        } else if (src->format == FOURCC('B', 'G', 'R', 'A')) {
            rgb[0] = p[2]; rgb[1] = p[1]; rgb[2] = p[0];
        } else if (src->format == FOURCC('A', 'R', 'G', 'B')) {
            /* little-endian word ARGB would be BGRA; this is byte order A,R,G,B */
            rgb[0] = p[1]; rgb[1] = p[2]; rgb[2] = p[3];
        } else {
            rgb[0] = p[0]; rgb[1] = p[1]; rgb[2] = p[2];
        }
    }
}

static void be32(unsigned char *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static int chunk(FILE *f, const char *type, const unsigned char *data, size_t len)
{
    unsigned char head[8], tail[4];
    be32(head, len);
    memcpy(head + 4, type, 4);
    uLong crc = crc32(0, head + 4, 4);
    if (len)
        crc = crc32(crc, data, len);
    be32(tail, crc);
    return fwrite(head, 1, 8, f) == 8 && fwrite(data, 1, len, f) == len &&
           fwrite(tail, 1, 4, f) == 4;
}

static int write_png(FILE *f, const unsigned char *rgb, int w, int h)
{
    size_t row = (size_t)w * 3, raw_len = (row + 1) * h;
    uLongf z_len = compressBound(raw_len);
    unsigned char *raw = malloc(raw_len), *z = malloc(z_len), ihdr[13] = { 0 };
    int ok = raw && z;
    if (ok) {
        for (int y = 0; y < h; y++) {
            raw[y * (row + 1)] = 0;   /* filter: none */
            memcpy(raw + y * (row + 1) + 1, rgb + y * row, row);
        }
        ok = compress2(z, &z_len, raw, raw_len, 6) == Z_OK;
    }
    if (ok) {
        be32(ihdr, w);
        be32(ihdr + 4, h);
        ihdr[8] = 8;    /* bit depth */
        ihdr[9] = 2;    /* truecolour */
        ok = fwrite("\x89PNG\r\n\x1a\n", 1, 8, f) == 8 &&
             chunk(f, "IHDR", ihdr, 13) && chunk(f, "IDAT", z, z_len) &&
             chunk(f, "IEND", ihdr, 0);
    }
    free(raw);
    free(z);
    return ok;
}

int cmd_shot(const struct options *o, const char *path, const char *method)
{
    size_t len = strlen(path);
    int png = len > 4 && !strcmp(path + len - 4, ".png");
    if (!png && !(len > 4 && !strcmp(path + len - 4, ".ppm"))) {
        fputs("file name must end in .png or .ppm\n", stderr);
        return EXIT_USAGE;
    }
    alarm(10);   /* never hang on the render server */

    struct source src;
    int rc = source_open(&src, o, method);
    if (rc)
        return rc;

    size_t n = (size_t)src.width * src.height;
    unsigned char *px = malloc(n * src.bpp), *rgb = malloc(n * 3);
    rc = EXIT_FAIL;
    uint64_t t0 = now_ticks();
    if (px && rgb) {
        if (!src.is_fb)
            src.render(0, CFSTR("LCD"), src.surface, 0, 0);
        if (source_read(&src, px)) {
            double ms = ticks_ms(now_ticks() - t0);
            describe("captured", src.surface);
            to_rgb(&src, px, rgb);
            size_t lit = 0;
            for (size_t i = 0; i < n; i++)
                lit += (rgb[3 * i] | rgb[3 * i + 1] | rgb[3 * i + 2]) != 0;
            FILE *f = fopen(path, "wb");
            int ok = 0;
            if (f) {
                if (png)
                    ok = write_png(f, rgb, src.width, src.height);
                else
                    ok = fprintf(f, "P6\n%d %d\n255\n", src.width, src.height) > 0 &&
                         fwrite(rgb, 3, n, f) == n;
                ok = !fclose(f) && ok;
            }
            printf("capture %.1f ms, non-black pixels %.1f%%%s\n", ms, 100.0 * lit / n,
                   src.global ? " (global surface)" : "");
            if (!ok)
                fprintf(stderr, "cannot write %s\n", path);
            else if (!lit)
                fputs("frame is completely black (screen off, or capture not allowed)\n", stderr);
            else
                rc = EXIT_OK;
        }
    }
    free(px);
    free(rgb);
    source_close(&src);
    return rc;
}

/* ---- bench ---- */

struct stat_ms { double sum, max; };

static void add(struct stat_ms *s, uint64_t t0, uint64_t t1)
{
    double ms = ticks_ms(t1 - t0);
    s->sum += ms;
    if (ms > s->max)
        s->max = ms;
}

static double cpu_seconds(void)
{
    struct rusage u;
    getrusage(RUSAGE_SELF, &u);
    return u.ru_utime.tv_sec + u.ru_stime.tv_sec +
           (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
}

static int system_ticks(double *busy, double *total)
{
    host_cpu_load_info_data_t load;
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    mach_port_t host = mach_host_self();
    kern_return_t kr = host_statistics(host, HOST_CPU_LOAD_INFO,
                                       (host_info_t)&load, &count);
    mach_port_deallocate(mach_task_self(), host);
    if (kr)
        return 0;
    *total = 0;
    for (int i = 0; i < CPU_STATE_MAX; i++)
        *total += load.cpu_ticks[i];
    *busy = *total - load.cpu_ticks[CPU_STATE_IDLE];
    return 1;
}

int cmd_bench(const struct options *o, const char *method, double seconds)
{
    alarm((unsigned)seconds + 5);

    struct source src;
    int rc = source_open(&src, o, method);
    if (rc)
        return rc;

    int w = src.width, h = src.height;
    size_t row = (size_t)w * src.bpp, len = row * h;
    unsigned char *cur = malloc(len), *prev = malloc(len);
    int tiles = ((w + 15) / 16) * ((h + 15) / 16);
    struct stat_ms cap = { 0, 0 }, copy = { 0, 0 }, cmp = { 0, 0 };
    double rows_changed = 0, tiles_changed = 0;
    int frames = 0, changed_frames = 0, dirty_changes = 0;
    int (*dirty)(void *) = find_sym(FW_QUARTZCORE, "CARenderServerGetDirtyFrameCount");
    int last_dirty = dirty ? dirty(NULL) : 0;

    rc = EXIT_FAIL;
    if (!cur || !prev || !source_read(&src, prev))
        goto out;

    double busy0 = 0, total0 = 0, busy1 = 0, total1 = 0;
    int have_sys = system_ticks(&busy0, &total0);
    double cpu0 = cpu_seconds();
    uint64_t start = now_ticks();

    while (ticks_ms(now_ticks() - start) < seconds * 1000) {
        uint64_t t0 = now_ticks();
        if (!src.is_fb)
            src.render(0, CFSTR("LCD"), src.surface, 0, 0);
        uint64_t t1 = now_ticks();
        if (!source_read(&src, cur))
            goto out;
        uint64_t t2 = now_ticks();

        int nrows = 0, ntiles = 0;
        for (int ty = 0; ty < h; ty += 16) {
            unsigned char dirty_tile[2048 / 16] = { 0 };
            for (int y = ty; y < ty + 16 && y < h; y++) {
                const unsigned char *a = cur + y * row, *b = prev + y * row;
                if (!memcmp(a, b, row))
                    continue;
                nrows++;
                for (int tx = 0; tx < w; tx += 16) {
                    int tw = w - tx < 16 ? w - tx : 16;
                    if (!dirty_tile[tx / 16] &&
                        memcmp(a + tx * src.bpp, b + tx * src.bpp, tw * src.bpp))
                        dirty_tile[tx / 16] = 1;
                }
            }
            for (int tx = 0; tx < w; tx += 16)
                ntiles += dirty_tile[tx / 16];
        }
        uint64_t t3 = now_ticks();

        add(&cap, t0, t1);
        add(&copy, t1, t2);
        add(&cmp, t2, t3);
        frames++;
        changed_frames += nrows != 0;
        rows_changed += 100.0 * nrows / h;
        tiles_changed += 100.0 * ntiles / tiles;
        if (dirty) {
            int d = dirty(NULL);
            dirty_changes += d != last_dirty;
            last_dirty = d;
        }
        unsigned char *tmp = cur;
        cur = prev;
        prev = tmp;

        if (o->fps) {
            double left = 1000.0 / o->fps - ticks_ms(now_ticks() - t0);
            if (left > 0)
                usleep(left * 1000);
        }
    }

    double wall = ticks_ms(now_ticks() - start) / 1000, cpu = cpu_seconds() - cpu0;
    have_sys = have_sys && system_ticks(&busy1, &total1);
    printf("method=%s size=%dx%d seconds=%.1f frames=%d fps=%.1f\n",
           method, w, h, wall, frames, frames / wall);
    printf("capture ms avg=%.2f max=%.2f%s\n", cap.sum / frames, cap.max,
           src.is_fb ? " (no render call)" : "");
    printf("copy    ms avg=%.2f max=%.2f\n", copy.sum / frames, copy.max);
    printf("compare ms avg=%.2f max=%.2f\n", cmp.sum / frames, cmp.max);
    printf("changed: frames=%d rows=%.1f%% tiles16=%.1f%% (averages over all frames)\n",
           changed_frames, rows_changed / frames, tiles_changed / frames);
    if (dirty)
        printf("dirty frame count changed %d times\n", dirty_changes);
    printf("cpu: this process %.0f%%", 100 * cpu / wall);
    if (have_sys && total1 > total0)
        printf(", whole system %.0f%%", 100 * (busy1 - busy0) / (total1 - total0));
    putchar('\n');
    rc = EXIT_OK;
out:
    free(cur);
    free(prev);
    source_close(&src);
    return rc;
}
