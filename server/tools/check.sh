#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Static checks of a built program or library.
# usage: check.sh <toolchain> <binary> [reviewed symbol lists...]
# LIBNAMES may name a file listing the install names of the dyld shared cache.
set -eu
TC=$1 BIN=$2
shift 2
T=$TC/linux/iphone/bin
here=$(dirname "$0")
bad=0
fail() { echo "FAIL: $*"; bad=1; }

echo "== $BIN"
"$T/lipo" -info "$BIN" | grep 'architecture: armv7$' || fail "architecture is not armv7 only"
"$T/otool" -L "$BIN"
"$T/otool" -l "$BIN" | grep -A3 LC_VERSION_MIN_IPHONEOS | grep 'version 6.0' || fail "minimum system is not 6.0"
if "$T/nm" -m "$BIN" | grep '(undefined' | grep -i weak; then fail "weak imports"; fi
if "$T/otool" -l "$BIN" | grep LC_LOAD_WEAK_DYLIB; then fail "weak libraries"; fi
if "$T/strings" -a "$BIN" | grep -E '/(home|Users)/'; then fail "host path in the binary"; fi
id=$("$T/otool" -D "$BIN" | sed 1d)
if [ -n "$id" ] && [ -n "${LIBNAMES:-}" ] && grep -qxF "$id" "$LIBNAMES"; then
    fail "install name $id is taken by the shared cache"
fi
"$T/nm" -u "$BIN" | LC_ALL=C sort -u > "$BIN.und"
echo "imported symbols: $(wc -l < "$BIN.und")"
if [ $# -gt 0 ]; then
    missing=$(cat "$@" "$here/symbols-ivnc.txt" | grep -v '^#' | LC_ALL=C sort -u | LC_ALL=C comm -13 - "$BIN.und")
    if [ -n "$missing" ]; then
        echo "$missing" | sed 's/^/  /'
        fail "symbols not in the reviewed lists"
    else
        echo "all imports are in the reviewed lists"
    fi
else
    echo "no symbol lists given: imports not checked"
fi
exit $bad
