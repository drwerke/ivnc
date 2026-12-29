/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Property list reader (XML or binary) based on CoreFoundation. */
#include "config.h"

#include <CoreFoundation/CoreFoundation.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

int config_read(const char *path, const char *const *keys, int n, struct cfg_value *out)
{
    static UInt8 buffer[65536];
    struct stat sb;
    ssize_t size = 0;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return 0;
    if (!fstat(fd, &sb) && S_ISREG(sb.st_mode) && sb.st_size > 0 &&
        sb.st_size <= (off_t)sizeof buffer)
        size = read(fd, buffer, sizeof buffer);
    close(fd);
    if (size <= 0)
        return 0;

    CFDataRef data = CFDataCreate(NULL, buffer, size);
    CFPropertyListRef list = data ?
        CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL) : NULL;
    if (data)
        CFRelease(data);
    int ok = list && CFGetTypeID(list) == CFDictionaryGetTypeID();
    for (int i = 0; ok && i < n; i++) {
        out[i].kind = CFG_ABSENT;
        out[i].number = 0;
        CFStringRef key = CFStringCreateWithCString(NULL, keys[i], kCFStringEncodingUTF8);
        CFTypeRef value = key ? CFDictionaryGetValue(list, key) : NULL;
        if (key)
            CFRelease(key);
        if (!value)
            continue;
        out[i].kind = CFG_OTHER;
        if (CFGetTypeID(value) == CFBooleanGetTypeID()) {
            out[i].kind = CFG_BOOL;
            out[i].number = CFBooleanGetValue(value) ? 1 : 0;
        } else if (CFGetTypeID(value) == CFNumberGetTypeID() &&
                   CFNumberGetValue(value, kCFNumberDoubleType, &out[i].number)) {
            out[i].kind = CFG_NUMBER;
        } else if (CFGetTypeID(value) == CFStringGetTypeID() &&
                   CFStringGetCString(value, out[i].string, sizeof out[i].string,
                                      kCFStringEncodingUTF8)) {
            out[i].kind = CFG_STRING;
        }
    }
    if (list)
        CFRelease(list);
    return ok;
}
