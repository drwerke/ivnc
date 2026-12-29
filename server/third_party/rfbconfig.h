/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Hand written replacement for the header CMake would generate for
 * LibVNCServer 0.9.15: server only, no threads, IPv6, TLS, websockets, SASL,
 * PNG or file transfer; system zlib, libjpeg-turbo for Tight. */
#ifndef _RFB_RFBCONFIG_H
#define _RFB_RFBCONFIG_H 1

#define LIBVNCSERVER_HAVE_FCNTL_H 1
#define LIBVNCSERVER_HAVE_GETTIMEOFDAY 1
#define LIBVNCSERVER_HAVE_LIBJPEG 1
#define LIBVNCSERVER_HAVE_LIBZ 1
#define LIBVNCSERVER_HAVE_NETINET_IN_H 1
#define LIBVNCSERVER_HAVE_SYS_SOCKET_H 1
#define LIBVNCSERVER_HAVE_SYS_STAT_H 1
#define LIBVNCSERVER_HAVE_SYS_TIME_H 1
#define LIBVNCSERVER_HAVE_SYS_TYPES_H 1
#define LIBVNCSERVER_HAVE_SYS_RESOURCE_H 1
#define LIBVNCSERVER_HAVE_UNISTD_H 1
#ifndef __APPLE__
#define LIBVNCSERVER_HAVE_ENDIAN_H 1
#endif

#define LIBVNCSERVER_PACKAGE_STRING "LibVNCServer 0.9.15"
#define LIBVNCSERVER_PACKAGE_VERSION "0.9.15"
#define LIBVNCSERVER_VERSION "0.9.15"
#define LIBVNCSERVER_VERSION_MAJOR "0"
#define LIBVNCSERVER_VERSION_MINOR "9"
#define LIBVNCSERVER_VERSION_PATCHLEVEL "15"

#define HAVE_LIBVNCSERVER_PID_T 1
#define HAVE_LIBVNCSERVER_SIZE_T 1
#define HAVE_LIBVNCSERVER_SOCKLEN_T 1

#include <sys/types.h>
#include <sys/socket.h>

#endif
