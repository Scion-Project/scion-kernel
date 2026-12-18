#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's environment sensors as iOS's HID events (drivers/input/ssp/hakios.shub_hid.h: ambient light,
# proximity, compass, barometer; what the iOS 27 tree's SweetHIDSensors.cpp sends) on this machine: tools/shub_hid_test.c
# built against it under the address and undefined-behaviour sanitizers and run over lines the hub really logged
# (tools/shub-hid/recorded.txt). Invalid readings must give no event, and nothing is sent before the first valid one.
# Then the same test against copies of the header each with one conversion or rule broken on purpose: every one must fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/shub_hid_test.c -o "$tmp/shub_hid_test"
"$tmp/shub_hid_test" tools/shub-hid/recorded.txt

# broken on purpose: name|sed expression on the header
h=drivers/input/ssp/hakios.shub_hid.h
mkdir -p "$tmp/drivers/input/ssp" "$tmp/tools"
cp tools/shub_hid_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "shub-hid: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/shub_hid_test.c" -o "$tmp/broken"
	if "$tmp/broken" tools/shub-hid/recorded.txt > "$tmp/out" 2>&1; then
		echo "shub-hid: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
barometer level in hPa, not kPa|s/\*kpa_fixed = (raw \* 8 + 2) \/ 5;/*kpa_fixed = raw * 16;/
barometer level in Pa|s/\*kpa_fixed = (raw \* 8 + 2) \/ 5;/*kpa_fixed = (raw * 8 + 2) \/ 5 * 100;/
barometer scale off by 25 %|s/\*kpa_fixed = (raw \* 8 + 2) \/ 5;/*kpa_fixed = (raw * 8 + 2) \/ 4;/
barometer range not checked|s/if (raw < SHUB_HID_HPA_MIN \* 4096 || raw > SHUB_HID_HPA_MAX \* 4096) {/if (raw < 0) {/
barometer range too narrow|s/#define SHUB_HID_HPA_MIN                300/#define SHUB_HID_HPA_MIN                1000/
barometer hundredths truncated|s/return (int32_t)(((int64_t)raw \* 100 + 2048) \/ 4096);/return (int32_t)((int64_t)raw * 100 \/ 4096);/
a negative lux taken|s/if (v0 < 0 || (uint32_t)v0 > SHUB_HID_LUX_MAX) {/if ((uint32_t)v0 > 0xffffffffu) {/
colour temperature never reported|s/return (v1 >= SHUB_HID_CCT_MIN \&\& v1 <= SHUB_HID_CCT_MAX) ? (uint32_t)v1 : 0;/return (uint32_t)v1 \& 0u;/
light sent on any change|s/return (uint64_t)diff \* 20 > a->lux || diff > 2 || now_us - a->at_us >= SHUB_HID_ALS_EVERY_US;/return diff > 0 || now_us - a->at_us >= SHUB_HID_ALS_EVERY_US;/
proximity byte 2 taken as near|s/if (v0 != 0 \&\& v0 != 1) {/if (v0 < 0) {/
proximity sent on every sample|s/return !p->have || p->mask != mask;/return p != NULL || mask != 0;/
magnetometer at the chip's 0.15 uT|s/return (int32_t)((int64_t)count \* 98304 \/ 100);/return (int32_t)((int64_t)count * 98304 \/ 10);/
magnetometer accuracy 4 taken|s/#define SHUB_HID_MAG_ACCURACY_MAX       3/#define SHUB_HID_MAG_ACCURACY_MAX       4/
BROKEN
echo "shub-hid: $n broken variants, each failed as it must"
