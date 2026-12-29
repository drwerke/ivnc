#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Download the pinned LibVNCServer release, verify it, unpack it into a new
# folder and apply the patches.  usage: fetch-libvncserver.sh <output folder>
# It never overwrites a previous tree: run "make clean" after changing a patch.
set -eu
VERSION=0.9.15
SHA256=62352c7795e231dfce044beb96156065a05a05c974e5de9e023d688d8ff675d7
URL=https://github.com/LibVNC/libvncserver/archive/refs/tags/LibVNCServer-$VERSION.tar.gz

top=$(cd "$(dirname "$0")/.." && pwd)
out=$1
tar=$top/third_party/dl/libvncserver-$VERSION.tar.gz
if [ -e "$out" ]; then
    echo "FAIL: $out already exists (run 'make clean' first)" >&2
    exit 1
fi
mkdir -p "$top/third_party/dl"
[ -f "$tar" ] || curl -sSfL -o "$tar" "$URL"
echo "$SHA256  $tar" | sha256sum -c - >/dev/null || { echo "FAIL: checksum of $tar" >&2; exit 1; }

mkdir -p "$out"
tar -xzf "$tar" -C "$out" --strip-components=1
for p in "$top"/patches/security/*.patch "$top"/patches/hardening/*.patch "$top"/patches/ios6/*.patch \
    "$top"/patches/performance/*.patch; do
    patch -s -d "$out" -p1 --no-backup-if-mismatch -F0 -i "$p"
done
cp "$top/third_party/rfbconfig.h" "$out/include/rfb/rfbconfig.h"
