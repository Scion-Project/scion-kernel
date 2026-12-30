#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Memory below an address for the S9's 32-bit DMA engines (drivers/core/hakios.lowmem.h; the fork's page allocator and
# IOKit's go through it) on this machine: tools/lowmem_test.c built against it under the address and undefined-behaviour
# sanitizers, and run. Then the same test against copies of the header each with one rule broken on purpose: every one
# must fail.
# usage: tools/lowmem-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/lowmem_test.c -o "$tmp/lowmem_test"
"$tmp/lowmem_test"

# broken on purpose: name|sed expression on the header
h=drivers/core/hakios.lowmem.h
mkdir -p "$tmp/drivers/core" "$tmp/tools"
cp tools/lowmem_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "lowmem: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/lowmem_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "lowmem: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
the scan runs on past a range's end|s/if (index < r\[i\].pages) {/if (index <= r[i].pages) {/
the scan does not move to the next range|s/index -= r\[i\].pages;/index -= 0;/
the scan forgets the last range|/^hakios_lowmem_page(/,/^}/s/i < n; i++/i + 1 < n; i++/
a ceiling of the array's first page counts as beside it|s/return max_pnum != 0 \&\& max_pnum < array_first;/return max_pnum != 0 \&\& max_pnum <= array_first;/
no ceiling counts as one|s/return max_pnum != 0 \&\& max_pnum < array_first;/return max_pnum < array_first;/
a page fits when its first byte does|s/max_phys - (pnum << shift) >= size - 1;/max_phys - (pnum << shift) >= size - size;/
a page above the ceiling fits|s/return (pnum << shift) <= max_phys \&\& /return /
no page fits any ceiling|s/if (pnum == 0 || pnum > (UINT64_MAX >> shift)) {/if (pnum > (UINT64_MAX >> shift)) {/
a page number that wraps is taken|s/if (pnum == 0 || pnum > (UINT64_MAX >> shift)) {/if (pnum == 0) {/
the last byte of RAM as a ceiling still binds|s/max_phys < ram_top - 1;/max_phys < ram_top;/
a ceiling is never looked at|s/return max_phys != 0 \&\& ram_top != 0 \&\& max_phys < ram_top - 1;/return false \&\& max_phys < ram_top;/
the check stops after the first page|s/for (uint64_t at = 0; at < bytes; at += size) {/for (uint64_t at = 0; at < bytes \&\& at < size; at += size) {/
the check skips the last, partial page|s/for (uint64_t at = 0; at < bytes; at += size) {/for (uint64_t at = 0; at + size <= bytes; at += size) {/
the check passes whatever it finds|s/return (int64_t)at;/continue;/
BROKEN
echo "lowmem: $n broken variants, each failed as it must"
