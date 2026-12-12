#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The software ISP that makes the S9's camera pictures (userland/src/camera_isp.c: RAW10 to 420f, 420v and BGRA) on this
# machine: tools/camera_isp_test.c built against it under the address and undefined-behaviour sanitizers, and run on
# frames made here. Levels, BT.601's colours, the four Bayer orders, the picture in eight pieces (as cameracaptured makes
# it), a turned sensor, lines' ends, and every quicker path against the reference one. Where the tree has cam_upstream=1's
# paths (isp_upstream in camera_isp.h) they are held to the same.
# usage: tools/camera-isp-test.sh [bench]     (bench: time per picture of each path here, optimised, no sanitizers)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
up=
if grep -q 'extern bool isp_upstream' userland/src/camera_isp.h; then
	up=-DHAVE_ISP_UPSTREAM
fi
if [ "${1:-}" = bench ]; then
	cc -O2 -Wall -Wextra -Werror $up -I userland/src tools/camera_isp_test.c userland/src/camera_isp.c -lm -o "$tmp/camera_isp_test"
	"$tmp/camera_isp_test" bench
	exit 0
fi
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all $up -I userland/src \
    tools/camera_isp_test.c userland/src/camera_isp.c -lm -o "$tmp/camera_isp_test"
"$tmp/camera_isp_test"
