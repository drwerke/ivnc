/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Darwin notifications shared with the settings panel. */
#include "backend.h"

#include <notify.h>

static int token = -1;

void changes_watch(void)
{
    int check;
    if (notify_register_check("io.github.drwerke.ivnc/changed", &token) != NOTIFY_STATUS_OK)
        token = -1;
    else
        notify_check(token, &check);    /* the first answer is always "yes" */
}

int changes_pending(void)
{
    int check = 0;
    return token >= 0 && notify_check(token, &check) == NOTIFY_STATUS_OK && check;
}

void status_notify(void)
{
    notify_post("io.github.drwerke.ivnc/status");
}
