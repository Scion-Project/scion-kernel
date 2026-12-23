#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The parsers of the shared Bluetooth half (Broadcom's, on a serial port) that read what the chip sends and are not in a plain-C header: the
# scan's events (inquiry results, LE advertising reports, the names in their data) and bt_trace's H4 reader (the vendor
# commands' filter is hakios.bt_vsc.h, tools/bt-vsc-test.sh). They are taken out of
# drivers/bluetooth/bcm/hakios.bcm_bt_scan.c and hakios.bcm_bt_trace.c as they stand, by the lines that begin and end them, and built with
# tools/bcm_bt_parsers_test.c (which stands in for the kernel's few functions they call) under the address and
# undefined-behaviour sanitizers, and run. If the driver's lines move so that a piece is not found, this fails.
# usage: tools/bcm-bt-parsers-test.sh
set -e
cd "$(dirname "$0")/.."
dir=drivers/bluetooth/bcm
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# piece FILE FROM TO: the lines from the one that begins with FROM up to the one before the one that begins with TO
piece() {
	awk -v from="$2" -v to="$3" '
		!on && index($0, from) == 1 { on = 1; found = 1 }
		on && index($0, to) == 1 { on = 0; ended = 1 }
		on { print }
		END { if (!found || !ended) { print "piece not found: " from > "/dev/stderr"; exit 1 } }' "$dir/$1"
}
{
	piece hakios.bcm_bt_scan.c '#define SCAN_MAX' '/* read events for up to ms'
	piece hakios.bcm_bt_trace.c 'static uint32_t trace_per_s;' '/* a new client: both readers'
} > "$tmp/bt_pieces.h"
grep -q 'scan_event(__unused void \*ctx, const uint8_t \*event)' "$tmp/bt_pieces.h"
grep -q '^bt_trace_bytes(struct h4_trace \*t' "$tmp/bt_pieces.h"
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$tmp" tools/bcm_bt_parsers_test.c \
    -o "$tmp/bcm_bt_parsers_test"
"$tmp/bcm_bt_parsers_test"
