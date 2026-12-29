#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The USB mass storage drop volume's descriptors, Bulk-Only requests and SCSI logic (drivers/usb/function/hakios.usb_msc.h,
# with the usb_msc=1 branches of hakios.usb_acm.h) on this machine: tools/usb_msc_test.c built against them under the
# address and undefined-behaviour sanitizers, and run. The headers are plain C.
# usage: tools/usb-msc-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/usb_msc_test.c -o "$tmp/usb_msc_test"
"$tmp/usb_msc_test"