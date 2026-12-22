#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the Galaxy S9's kernel changes while the screen is off (drivers/power/exynos/suspend/hakios.screen_off.h, the fork's governor and
# touch driver go through it) on this machine: tools/screen_off_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. The header is plain C.
# usage: tools/screen-off-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/screen_off_test.c \
    -o "$tmp/screen_off_test"
"$tmp/screen_off_test"
