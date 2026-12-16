#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The framebuffer stand-in's display off and on in the panel (drivers/display/sweetfb/hakios.sweetfb_fadeoff.h, which the
# ios-27 kernel's iokit/Kernel/arm/SweetFramebuffer.cpp takes through drivers/map) on this machine:
# tools/sweetfb_fadeoff_test.c drives it with a model of iOS 27's locks and wakes on phone 2 under the address and
# undefined-behaviour sanitizers, and shows six broken variants failing. The header is plain C.
# usage: tools/sweetfb-fadeoff-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetfb_fadeoff_test.c -o "$tmp/sweetfb_fadeoff_test"
"$tmp/sweetfb_fadeoff_test" "${1:-200}"
