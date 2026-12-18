#!/bin/bash
# SPDX-License-Identifier: MIT-0
# cmdline-haptics.sh LINE: the S9 boot line as make-boot-image.sh packs it, for the vibration motor.
# Test and automation images never drive the motor (phones on a desk in a family home; docs/ios27/HAPTICS.md "Test phones
# stay silent"): every haptics=1 (the motor) on the line becomes haptics=2 (the dry run: /dev/hakios-haptic made and
# counted, nothing mapped, the motor never driven). Same length, so the 607-byte limit is not touched.
# USER_IMAGE=1: a user or demo image, the line kept as given (haptics=1: the motor). Any other value but 0 or empty: refused.
# The line on stdout; one line on stderr when it changed or was kept on purpose. tests: gate/tests/quiet_motor_test.sh
set -eu
[ $# = 1 ] || { echo "usage: cmdline-haptics.sh LINE" >&2; exit 2; }
case "${USER_IMAGE:-0}" in
1) case " $1 " in *" haptics=1 "* | *" haptics=0x1 "*) echo "make-boot-image: USER_IMAGE=1: a user image, haptics=1 kept (the motor)" >&2 ;; esac
	printf '%s\n' "$1"; exit 0 ;;
0 | '') ;;
*) echo "make-boot-image: USER_IMAGE=1 (a user image, the motor) or 0/unset (a test image); got '$USER_IMAGE'" >&2; exit 2 ;;
esac
out=$(printf '%s\n' "$1" | sed -E -e 's/(^| )haptics=(1|0x1)( |$)/\1haptics=2\3/g' -e 's/(^| )haptics=(1|0x1)( |$)/\1haptics=2\3/g')
[ "$out" = "$1" ] || echo "make-boot-image: a test image: haptics=1 -> haptics=2 (the dry run, the motor never driven; USER_IMAGE=1 for a user image)" >&2
printf '%s\n' "$out"
