/* SPDX-License-Identifier: GPL-3.0-or-later */
/* LibVNCServer is built without its HTTP server (httpd.c). */
#include <rfb/rfb.h>

void rfbHttpInitSockets(rfbScreenInfoPtr screen) { (void)screen; }
void rfbHttpShutdownSockets(rfbScreenInfoPtr screen) { (void)screen; }
void rfbHttpCheckFds(rfbScreenInfoPtr screen) { (void)screen; }
