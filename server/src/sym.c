/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Run-time symbol lookup and clock. */
#include "common.h"

#include <dlfcn.h>
#include <mach/mach_time.h>

void *find_sym(const char *framework, const char *name)
{
    void *handle = dlopen(framework, RTLD_LAZY | RTLD_GLOBAL);
    return handle ? dlsym(handle, name) : NULL;
}

void *load_sym(const char *framework, const char *name)
{
    void *handle = dlopen(framework, RTLD_LAZY | RTLD_GLOBAL);
    if (!handle) {
        fprintf(stderr, "MISSING framework: %s (%s)\n", framework, dlerror());
        return NULL;
    }
    void *sym = dlsym(handle, name);
    if (!sym)
        fprintf(stderr, "MISSING symbol: %s in %s\n", name, framework);
    return sym;
}

uint64_t now_ticks(void)
{
    return mach_absolute_time();
}

double ticks_ms(uint64_t ticks)
{
    static mach_timebase_info_data_t tb;
    if (!tb.denom)
        mach_timebase_info(&tb);
    return (double)ticks * tb.numer / tb.denom / 1e6;
}
