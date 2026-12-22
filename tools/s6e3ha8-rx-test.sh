#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9 panel's reads (drivers/display/panel/s6e3ha8/hakios.s6e3ha8_rx.h, how bsd/dev/hakios.s6e3ha8.c takes a DCS read's
# answer from the DSIM and tries again) on this machine: tools/s6e3ha8_rx_test.c, a made-up DSIM and panel, built
# against it under the address and undefined-behaviour sanitizers, and run, broken variants included. The header is plain
# C: nothing of the kernel.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/s6e3ha8_rx_test.c \
	-o "$tmp/s6e3ha8_rx_test"
"$tmp/s6e3ha8_rx_test"
