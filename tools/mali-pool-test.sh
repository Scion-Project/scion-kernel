#!/bin/sh
# SPDX-License-Identifier: MIT-0
# drivers/gpu/mali/hakios.mali_pool.h (the closed GPU buffers the Galaxy S9 keeps for the next of their size) on this machine,
# under the address and undefined-behaviour sanitizers; then with one rule broken at a time, each of which has to fail.
# usage: tools/mali-pool-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=drivers/gpu/mali

run() { # the header's directory, the warnings
	cc -O1 -g $2 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/mali_pool_test.c -o "$tmp/t" || return 2
	"$tmp/t"
}
run "$src" "-Wall -Wextra -Werror"

caught=0
mkdir "$tmp/m"
while IFS='~' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$src/hakios.mali_pool.h" > "$tmp/m/hakios.mali_pool.h"
	if cmp -s "$src/hakios.mali_pool.h" "$tmp/m/hakios.mali_pool.h"; then echo "mali-pool-test: '$name' changed nothing"; exit 1; fi
	set +e; run "$tmp/m" -w > "$tmp/log" 2>&1; status=$?; set -e
	[ $status != 2 ] || { cat "$tmp/log"; echo "mali-pool-test: '$name' does not compile"; exit 1; }
	[ $status != 0 ] || { echo "mali-pool-test: NOT CAUGHT: $name"; exit 1; }
	caught=$((caught + 1))
done <<'BROKEN'
a buffer given twice~s/^	p->count--;$//
its pages still counted~s/^	p->pages -= p->kept\[at\].pages;$//
a gap left in the list~s/p->kept\[i\] = p->kept\[i + 1\];/;/
the newest thrown out first~s/mali_pool_remove(p, 0)/mali_pool_remove(p, p->count - 1)/
no place made in a full list~s/(p->pages > pages || p->count == MALI_POOL_BUFFERS)/(p->pages > pages)/
one past the list~s/ || p->count == MALI_POOL_BUFFERS || / || /
over the cap~s/ || p->pages + pages > p->cap) {/) {/
a page short of the cap~s/p->pages + pages > p->cap/p->pages + pages >= p->cap/
one buffer takes all the room~s/pages <= p->cap \/ 2/pages <= p->cap/
a larger buffer given~s/if (p->kept\[i - 1\].pages == pages) {/if (p->kept[i - 1].pages >= pages) {/
a smaller buffer given~s/if (p->kept\[i - 1\].pages == pages) {/if (p->kept[i - 1].pages <= pages) {/
the oldest given~s/for (uint32_t i = p->count; i > 0; i--) {/for (uint32_t i = 1; i <= p->count; i++) {/
BROKEN
echo "mali-pool-test: all of it holds, and each of the $caught variants broken on purpose was caught"
