#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Run the portable framebuffer rasterizer under address and undefined-behaviour sanitizers.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -O1 -g -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    tools/sweetfb_raster_test.c -o "$tmp/sweetfb_raster_test"
"$tmp/sweetfb_raster_test"
