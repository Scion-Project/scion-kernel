#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The framebuffer stand-in's lock blank (drivers/display/sweetfb/hakios.sweetfb_lockblank.h, which the ios-27 kernel's
# iokit/Kernel/arm/SweetFramebuffer.cpp takes through profiles/ios-27.copy) on this machine: tools/sweetfb_lockblank_test.c
# drives it with a model of iOS 27's locks, wakes, lost presses, still apps, notifications and its own display off, under
# the address and undefined-behaviour sanitizers, and shows four broken rules failing. The header is plain C.
# usage: tools/sweetfb-lockblank-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetfb_lockblank_test.c -o "$tmp/sweetfb_lockblank_test"
"$tmp/sweetfb_lockblank_test" "${1:-300}"
