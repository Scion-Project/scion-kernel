#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The vsync tick locked to the panel's refresh (drivers/display/sweetfb/hakios.sweetfb_phaselock.h, which the
# ios-27 kernel's iokit/Kernel/arm/SweetFramebuffer.cpp takes through drivers/map) on this machine:
# tools/sweetfb_phaselock_test.c drives it with a model of the panel, the tick timer and the edge probe under the address and
# undefined-behaviour sanitizers, and shows four broken variants failing. The header is plain C.
# usage: tools/sweetfb-phaselock-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetfb_phaselock_test.c -o "$tmp/sweetfb_phaselock_test"
"$tmp/sweetfb_phaselock_test" "${1:-100}"
