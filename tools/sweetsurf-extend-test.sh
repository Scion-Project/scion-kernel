#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which extended pixels of a plane the IOSurface stand-in passes on (drivers/display/sweetsurf/hakios.sweetsurf_extend.h, which the ios-27
# kernel's iokit/Kernel/arm/SweetSurface.cpp takes through profiles/ios-27.copy), on this machine: tools/sweetsurf_extend_test.c
# under the address and undefined-behaviour sanitizers. Then the same test against copies of the header each with one rule
# broken on purpose: every one must fail.
# usage: tools/sweetsurf-extend-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/sweetsurf_extend_test.c -o "$tmp/sweetsurf_extend_test"
"$tmp/sweetsurf_extend_test"

# broken on purpose: name|sed expression on the header
h=drivers/display/sweetsurf/hakios.sweetsurf_extend.h
mkdir -p "$tmp/drivers/display/sweetsurf" "$tmp/tools"
cp tools/sweetsurf_extend_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "sweetsurf-extend: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/sweetsurf_extend_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "sweetsurf-extend: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
the last row may leave the memory|s/ + right <= alloc/ <= alloc/
the pixels above forgotten|s/above \* row + left <= p->offset/left <= p->offset/
the pixels on the left forgotten|s/above \* row + left <= p->offset/above * row <= p->offset/
a row longer than the rows|s/right > row - left/0/
32 bits for the width|s/((uint64_t)p->width + extended\[SSE_RIGHT\] + ew - 1)/(uint32_t)(p->width + extended[SSE_RIGHT] + ew - 1)/
32 bits for the height|s/((uint64_t)p->height + extended\[SSE_BOTTOM\] + eh - 1)/(uint32_t)(p->height + extended[SSE_BOTTOM] + eh - 1)/
a part of an element not counted|s/extended\[SSE_RIGHT\] + ew - 1)/extended[SSE_RIGHT])/
right and left swapped|s/enum { SSE_RIGHT, SSE_BOTTOM, SSE_LEFT/enum { SSE_LEFT, SSE_BOTTOM, SSE_RIGHT/
BROKEN
echo "sweetsurf-extend: $n broken variants, every one failed"
