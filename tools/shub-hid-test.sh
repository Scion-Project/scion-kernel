#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's environment sensors as iOS's HID events (drivers/input/ssp/hakios.shub_hid.h: ambient light,
# proximity, compass, barometer; what the iOS 27 tree's SweetHIDSensors.cpp sends) on this machine: tools/shub_hid_test.c
# built against it under the address and undefined-behaviour sanitizers and run over lines the hub really logged
# (tools/shub-hid/recorded.txt). Invalid readings must give no event, and nothing is sent before the first valid one.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/shub_hid_test.c -o "$tmp/shub_hid_test"
"$tmp/shub_hid_test" tools/shub-hid/recorded.txt
