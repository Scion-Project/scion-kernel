#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which IOSurface pixel formats the IOSurface stand-in refuses to make (drivers/display/sweetsurf/hakios.sweetsurf_format.h,
# which the ios-27 kernel's iokit/Kernel/arm/SweetSurface.cpp takes through profiles/ios-27.copy), on this machine:
# tools/sweetsurf_format_test.c checks every top byte in every sweetsurfcomp= mode, the plain and compressed spellings by
# name, the log throttle and the FourCC rendering, under the address and undefined-behaviour sanitizers.
# usage: tools/sweetsurf-format-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetsurf_format_test.c \
    -o "$tmp/sweetsurf_format_test"
"$tmp/sweetsurf_format_test"
