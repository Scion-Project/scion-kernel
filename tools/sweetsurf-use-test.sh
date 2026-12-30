#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How the IOSurface stand-in counts who uses a surface (drivers/display/sweetsurf/hakios.sweetsurf_use.h, which the ios-27
# kernel's iokit/Kernel/arm/SweetSurface.cpp takes through profiles/ios-27.copy), on this machine: tools/sweetsurf_use_test.c
# under the address and undefined-behaviour sanitizers. Then the same test against copies of the header each with one rule
# broken on purpose: every one must fail.
# usage: tools/sweetsurf-use-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/sweetsurf_use_test.c -o "$tmp/sweetsurf_use_test"
"$tmp/sweetsurf_use_test"

# broken on purpose: name|sed expression on the header
h=drivers/display/sweetsurf/hakios.sweetsurf_use.h
mkdir -p "$tmp/drivers/display/sweetsurf" "$tmp/tools"
cp tools/sweetsurf_use_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "sweetsurf-use: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/sweetsurf_use_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "sweetsurf-use: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
nothing counted (the old stand-in)|s/__atomic_fetch_add(&page\[category\], up ? 1u : ~0u, __ATOMIC_ACQ_REL);/(void)page;/
one count for both categories|s/__atomic_fetch_add(&page\[category\]/__atomic_fetch_add(\&page[0]/
a count nobody held taken back|s/ || (!up \&\& held\[category\] == 0)//
a third category|s/category >= SSU_CATEGORIES/category > SSU_CATEGORIES/
a dead process's count kept|s/__atomic_fetch_sub(&page\[c\], held\[c\]/__atomic_fetch_sub(\&page[c], 0u/
given back twice|s/held\[c\] = 0;//
the counts at another place|s/#define SSU_STATE_OFFSET        0x18u/#define SSU_STATE_OFFSET        0x14u/
the way back lost|s/return found ? value \& SSU_BOOK_ALL :/(void)value; return found ? SSU_BOOK_ALL :/
the board's own ignored|s/board_on ? SSU_BOOK_ALL : SSU_BOOK_RELEASE/((void)board_on, SSU_BOOK_ALL)/
BROKEN
echo "sweetsurf-use: $n broken variants, every one failed"
