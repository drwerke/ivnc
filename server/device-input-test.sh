#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# SENDS INPUT to the device. Runs only with --send-input and explicit actions.
# usage: device-input-test.sh <folder> --send-input ACTION...
#   home | lock | swipe left|right|up|down | wheel up|down | tap X Y |
#   type TEXT | enter | backspace
dir=$1
if [ $# -lt 3 ] || [ "$2" != --send-input ] || [ ! -x "$dir/ivncd" ]; then
    echo "usage: $0 <folder with ivncd> --send-input ACTION...   (sends real input)"
    exit 2
fi
exec python3 -B "$dir/device_test.py" "$@"
