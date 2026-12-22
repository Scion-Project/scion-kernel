#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's vibration motor rules (drivers/haptic/max77705/hakios.max77705_haptic.h: the iOS 27 fork's
# bsd/dev/starlte_haptic.c, haptics=1) on this machine: tools/max77705_haptic_test.c built against them under the address
# and undefined-behaviour sanitizers, and run. Among other things it proves that a write to any register off the motor's
# allow-list (the charger, the fuel gauge, the USB-C switch, anything) is refused without touching the bus.
# usage: tools/max77705-haptic-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I drivers/haptic tools/max77705_haptic_test.c \
    -o "$tmp/max77705_haptic_test"
"$tmp/max77705_haptic_test"
