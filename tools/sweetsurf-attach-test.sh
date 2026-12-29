#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How the IOSurface stand-in stores a surface's attachments (drivers/display/sweetsurf/hakios.sweetsurf_attach.h, which
# the ios-27 kernel's iokit/Kernel/arm/SweetSurface.cpp takes through profiles/ios-27.copy for user client selector 27 and
# traps 8 and 9),
# on this machine: tools/sweetsurf_attach_test.c under the address and undefined-behaviour sanitizers. Then the same test
# against copies of the header each with one rule broken on purpose: every one must fail.
# usage: tools/sweetsurf-attach-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/sweetsurf_attach_test.c -o "$tmp/sweetsurf_attach_test"
"$tmp/sweetsurf_attach_test"

# broken on purpose: name|sed expression on the header
h=drivers/display/sweetsurf/hakios.sweetsurf_attach.h
mkdir -p "$tmp/drivers/display/sweetsurf" "$tmp/tools"
cp tools/sweetsurf_attach_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "sweetsurf-attach: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/sweetsurf_attach_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "sweetsurf-attach: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
selector 27 stores nothing (the old stand-in)|s/stored |= 1ull << i;/continue;/
the mask ignored|s/if ((req->mask \& (1ull << i)) == 0 || /if (/
a field the size cuts stored anyway|s/ || (uint64_t)f->offset + f->size > req->size//
the alpha tag one byte off|s/{ 0x5c, 8 }, { 0x64, 1 },/{ 0x5c, 8 }, { 0x67, 1 },/
the iOS 16 layout (attachments at +0x30)|s/#define SSA_STATE_OFFSET        0x34u/#define SSA_STATE_OFFSET        0x30u/
the iOS 16 struct (size at +0x70)|s/#define SSA_IN_SIZE             0x88u/#define SSA_IN_SIZE             0x70u/
the struct's mask and size swapped|s/req->size = ssa_get64(in + SSA_IN_SIZE);/req->size = ssa_get64(in + SSA_IN_MASK);/
a size past the room accepted|s/return req->size <= SSA_BYTES;/return 1;/
the boot argument's way back lost|s/return !found || value != 0;/(void)found; (void)value; return 1;/
removal clears nothing (the old stand-in)|s/page\[ssa_fields\[i\].offset + b\] = 0;/(void)page;/
removal ignores its mask|s/(mask \& (1ull << i)) != 0 \&\& b < ssa/b < ssa/
removal leaves a field's last byte|s/b < ssa_fields\[i\].size; b++/b + 1 < ssa_fields[i].size; b++/
unknown bits reported as cleared|s/mask \&= SSA_ALL_FIELDS;//
BROKEN
echo "sweetsurf-attach: $n broken variants, every one failed"
