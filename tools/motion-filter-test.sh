#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Compass's attitude and heading from the raw sensors (userland/src/motion_filter.h) on this machine: tools/motion_filter_test.c
# built against it under the address and undefined-behaviour sanitizers, and run with made-up sensors. Nothing talks to a phone.
# usage: tools/motion-filter-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I userland/src \
    tools/motion_filter_test.c -o "$tmp/motion_filter_test" -lm
"$tmp/motion_filter_test"
