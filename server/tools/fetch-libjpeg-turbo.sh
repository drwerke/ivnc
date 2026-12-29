#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Download the pinned libjpeg-turbo release, verify it and unpack it, unchanged,
# into a new folder.  usage: fetch-libjpeg-turbo.sh <output folder>
set -eu
VERSION=3.2.2
SHA256=6d47c2b56790451c118a7a5d6a905c7a0f0ca51ba7adeaf5321f576d95ed385a
URL=https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/$VERSION/libjpeg-turbo-$VERSION.tar.gz

top=$(cd "$(dirname "$0")/.." && pwd)
out=$1
tar=$top/third_party/dl/libjpeg-turbo-$VERSION.tar.gz
if [ -e "$out" ]; then
    echo "FAIL: $out already exists" >&2
    exit 1
fi
mkdir -p "$top/third_party/dl"
[ -f "$tar" ] || curl -sSfL -o "$tar" "$URL"
echo "$SHA256  $tar" | sha256sum -c - >/dev/null || { echo "FAIL: checksum of $tar" >&2; exit 1; }

mkdir -p "$out"
tar -xzf "$tar" -C "$out" --strip-components=1
