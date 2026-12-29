#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Stands for "ivncd passwd --stdin": the password chooses what happens.
[ "$*" = "passwd --stdin" ] || exit 2
IFS= read -r line || exit 1
case $line in
saveme) exit 0 ;;
exit-?) exit "${line#exit-}" ;;
'crash!') kill -SEGV $$ ;;
'hang!!') exec sleep 10 ;;
esac
exit 1
