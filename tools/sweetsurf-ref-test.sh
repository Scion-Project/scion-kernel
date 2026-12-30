#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How the IOSurface stand-in lets a surface go (drivers/display/sweetsurf/hakios.sweetsurf_ref.h, which the ios-27
# kernel's iokit/Kernel/arm/SweetSurface.cpp takes through profiles/ios-27.copy), on this machine: tools/sweetsurf_ref_test.c
# under the address and undefined-behaviour sanitizers. Then the same test against copies of the header each with one rule
# broken on purpose: every one must fail.
# usage: tools/sweetsurf-ref-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/sweetsurf_ref_test.c -o "$tmp/sweetsurf_ref_test"
"$tmp/sweetsurf_ref_test"

# broken on purpose: name|sed expression on the header
h=drivers/display/sweetsurf/hakios.sweetsurf_ref.h
mkdir -p "$tmp/drivers/display/sweetsurf" "$tmp/tools"
cp tools/sweetsurf_ref_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "sweetsurf-ref: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/sweetsurf_ref_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "sweetsurf-ref: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
one count at each trap (the old stand-in)|s/r->going++;/r->count--;/
a going one is found again|s/r->count > r->going/r->count != 0/
trap 5 takes the oldest, going or not|s/r->going != 0 ? 2 :/0 ? 2 :/
a going count stays marked|s/r->going--;/(void)0;/
the mapping goes at trap 4|s/return r->count > r->going/return r->count > r->going || r->going/
trap 5 alone finds nothing|s/r->count != 0 ? 1 : 0/0/
the last one kept|s/return --r->count == 0;/return --r->count == 1;/
BROKEN
echo "sweetsurf-ref: $n broken variants, every one failed"
