/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PC test stand-in for config_cf.c: flat XML property lists only. */
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int config_read(const char *path, const char *const *keys, int n, struct cfg_value *out)
{
    char text[8192], tag[80];
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    size_t size = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[size] = 0;
    if (!strstr(text, "<plist") || !strstr(text, "</dict>") || !strstr(text, "</plist>"))
        return 0;
    for (int i = 0; i < n; i++) {
        out[i].kind = CFG_ABSENT;
        out[i].number = 0;
        snprintf(tag, sizeof tag, "<key>%s</key>", keys[i]);
        const char *v = strstr(text, tag);
        if (!v)
            continue;
        v += strlen(tag);
        v += strspn(v, " \t\r\n");
        out[i].kind = CFG_OTHER;
        if (!strncmp(v, "<true/>", 7) || !strncmp(v, "<false/>", 8)) {
            out[i].kind = CFG_BOOL;
            out[i].number = v[1] == 't';
        } else if (!strncmp(v, "<integer>", 9) || !strncmp(v, "<real>", 6)) {
            out[i].kind = CFG_NUMBER;
            out[i].number = strtod(strchr(v, '>') + 1, NULL);
        } else if (!strncmp(v, "<string>", 8)) {
            size_t len = strcspn(v + 8, "<");
            if (len < sizeof out[i].string) {
                out[i].kind = CFG_STRING;
                memcpy(out[i].string, v + 8, len);
                out[i].string[len] = 0;
            }
        }
    }
    return 1;
}
