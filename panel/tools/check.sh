#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Static checks of the built bundle.
# usage: check.sh <toolchain> <binary> [reviewed symbol lists...]
set -eu
TC=$1 BIN=$2
shift 2
T=$TC/linux/iphone/bin
here=$(dirname "$0")
bad=0
fail() { echo "FAIL: $*"; bad=1; }

"$T/lipo" -info "$BIN" | grep 'architecture: armv7$' || fail "architecture is not armv7 only"
"$T/otool" -hv "$BIN" | grep -q ' BUNDLE ' || fail "not a Mach-O bundle"
"$T/otool" -l "$BIN" | grep -A3 LC_VERSION_MIN_IPHONEOS | grep 'version 6.0' || fail "minimum system is not 6.0"
"$T/otool" -l "$BIN" | grep -q LC_CODE_SIGNATURE || fail "not signed"
"$T/otool" -L "$BIN"
if "$T/nm" -m "$BIN" | grep -E '\(undefined[^)]*\) weak '; then fail "weak imports"; fi
if "$T/otool" -l "$BIN" | grep LC_LOAD_WEAK_DYLIB; then fail "weak libraries"; fi
if grep -raE '/(home|Users)/' build/root build/DEBIAN; then fail "host path in the files"; fi
"$T/nm" -u "$BIN" | LC_ALL=C sort -u > build/undefined.txt
echo "imported symbols: $(wc -l < build/undefined.txt)"
missing=$(cat "$here/symbols.txt" "$@" | grep -v '^#' | LC_ALL=C sort -u |
    LC_ALL=C comm -13 - build/undefined.txt)
if [ -n "$missing" ]; then
    echo "$missing" | sed 's/^/  /'
    fail "symbols not in the reviewed lists"
else
    echo "all imports are in the reviewed lists"
fi
exit $bad
