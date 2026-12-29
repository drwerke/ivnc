/* SPDX-License-Identifier: GPL-3.0-or-later */
/* screen.c with its NEON code paths, on the PC. */
#include "screen.h"

#include <stdio.h>

int main(void)
{
    int failures = screen_check(12345, 1000);
    if (!screen_uses_neon())
        failures++;
    printf("%d differences\n", failures);
    return failures != 0;
}
