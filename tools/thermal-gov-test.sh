#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's thermal governor (drivers/power/exynos/thermal/hakios.thermal_gov.h: the levels the iOS 27 kernel's TMU driver
# steps through and the caps its CPU governor and GPU driver apply) on this machine: tools/thermal_gov_test.c built against
# it under the address and undefined-behaviour sanitizers, and run. The header is plain C.
# usage: tools/thermal-gov-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I drivers/power/thermal tools/thermal_gov_test.c \
    -o "$tmp/thermal_gov_test"
"$tmp/thermal_gov_test"
