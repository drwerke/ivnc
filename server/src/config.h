/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reading of the property list given with --config. Implemented with
 * CoreFoundation on the device (config_cf.c); the PC tests use a minimal XML
 * reader (host/fake_config.c). */
#ifndef IVNC_CONFIG_H
#define IVNC_CONFIG_H

enum cfg_kind { CFG_ABSENT, CFG_BOOL, CFG_NUMBER, CFG_STRING, CFG_OTHER };

struct cfg_value {
    enum cfg_kind kind;
    double number;       /* the value of a number, 0 or 1 for a boolean */
    char string[16];     /* a longer string is CFG_OTHER */
};

/* Looks up 'n' keys in the top level dictionary. Returns 0 if the file is
 * missing, too large or not a property list dictionary. */
int config_read(const char *path, const char *const *keys, int n, struct cfg_value *out);

#endif
