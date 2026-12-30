#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The S9 backlight's rules (drivers/display/sweetfb/hakios.sweetbl_policy.h, which the ios-27 kernel's
# iokit/Kernel/arm/SweetBacklight.cpp and SweetFramebuffer.cpp take through profiles/ios-27.copy) on this machine:
# tools/sweetbl_policy_test.c checks what CoreBrightness is given, when iOS's display off is honoured and when the service
# withdraws itself, under the address and undefined-behaviour sanitizers; then seven broken copies of the header must fail.
# usage: tools/sweetbl-policy-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
h=drivers/display/sweetfb/hakios.sweetbl_policy.h
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetbl_policy_test.c -o "$tmp/t" -lm
"$tmp/t" "${1:-300}"
cc -O1 -g -Wall -Wextra -DARM64_BOARD_CONFIG_FRANKEL -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetbl_policy_test.c -o "$tmp/p" -lm
"$tmp/p" "${1:-300}"     # the Pixel 10's range
# broken copies: each must be caught
mkdir -p "$tmp/drivers/display/sweetfb" "$tmp/tools"
cp tools/sweetbl_policy_test.c "$tmp/tools/"
n=0
broken() {
	n=$((n + 1))
	sed "$1" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then echo "sweetbl-policy-test: broken copy $n ($2) did not change the header"; exit 1; fi
	cc -O1 -w "$tmp/tools/sweetbl_policy_test.c" -o "$tmp/b$n" -lm
	if timeout 60 "$tmp/b$n" 50 2>/dev/null >/dev/null; then echo "sweetbl-policy-test: broken copy $n ($2) passed"; exit 1; fi
	echo "sweetbl-policy-test: broken copy $n fails as it should: $2"
}
broken 's/{ "lMinPanel", SBL_FIX(SBL_NITS_MIN) },//' "a calibration key missing"
broken 's/0x01b214fc, 0x01f40000/0x01f40000, 0x01b214fc/' "a nits table that falls at the top"
broken 's/now - first_power >= SBL_OFF_SETTLE_NS/now - first_power >= 0/' "the boot's own display off honoured"
broken 's/r->short_deaths = 0;//' "a long life not starting the count again"
broken 's/r->withdrawn || !published || pid/r->withdrawn || pid/' "deaths counted with no service published"
broken 's/return sweetsleep == 0;/return 0;/' "system sleep left allowed"
broken 's/ || pid == r->last_pid) {/) {/' "each framebuffer client of one process counted"
