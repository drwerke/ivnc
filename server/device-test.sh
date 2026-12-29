#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Read-only checks on the device: nothing is tapped, pressed or typed.
# usage: device-test.sh <folder containing ivnc-probe>
# The screenshots are written to the same folder and show whatever is on screen.
dir=$1
[ -n "$dir" ] && [ -x "$dir/ivnc-probe" ] || { echo "usage: $0 <folder with ivnc-probe>"; exit 2; }
probe=$dir/ivnc-probe
pass=0
fail=0

run() {
    name=$1
    shift
    echo "== $name"
    "$probe" "$@"
    rc=$?
    if [ $rc -eq 0 ]; then
        echo "ok: $name"
        pass=$((pass + 1))
    else
        echo "FAIL: $name (exit $rc)"
        fail=$((fail + 1))
    fi
}

run "info" info
run "shot render" shot "$dir/shot-render.png" render
run "shot fb" shot "$dir/shot-fb.png" fb
run "bench render" bench render 5
run "bench fb" bench fb 5

echo "passed $pass, failed $fail"
[ $fail -eq 0 ]
