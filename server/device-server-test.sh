#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Server test on the device: no input is sent (the server runs view only).
# usage: device-server-test.sh <folder with ivncd, vncclient.py, device_test.py>
dir=$1
[ -n "$dir" ] && [ -x "$dir/ivncd" ] && [ -f "$dir/device_test.py" ] ||
    { echo "usage: $0 <folder with ivncd, vncclient.py and device_test.py>"; exit 2; }
exec python3 -B "$dir/device_test.py" "$dir"
