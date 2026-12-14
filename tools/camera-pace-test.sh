#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The camera frame worker's arithmetic (userland/src/camera_pace.h: ticks as microseconds, cam_pace's steps,
# cam_idle_stop's count) on this machine: tools/camera_pace_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. The header is plain C.
# usage: tools/camera-pace-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I userland/src \
    tools/camera_pace_test.c -o "$tmp/camera_pace_test"
"$tmp/camera_pace_test"
