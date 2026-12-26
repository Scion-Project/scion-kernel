#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The map of the disk whose writes stay in memory (drivers/storage/overlay/hakios.overlay.h) on this machine: tools/overlay_test.c under
# the address and undefined-behaviour sanitizers, then against copies of the header with one mistake each, every one of which must fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
build() { cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/overlay_test.c -o "$2"; }
build drivers/storage/overlay "$tmp/t"; "$tmp/t"
n=0
mistake() { # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1)); mkdir "$tmp/m$n"
	python3 - drivers/storage/overlay/hakios.overlay.h "$tmp/m$n/hakios.overlay.h" "$1" "$2" <<'PY'
import sys
src, dst, was, bad = sys.argv[1:]
t = open(src).read()
if t.count(was) != 1: sys.exit("overlay-test: the line of a mistake is not there exactly once: " + was)
open(dst, "w").write(t.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/t"
	if ASAN_OPTIONS=detect_leaks=0 timeout 60 "$tmp/m$n/t" >/dev/null 2>&1; then echo "overlay-test: NOT CAUGHT: $3" >&2; exit 1; fi
	echo "overlay-test: caught: $3"
}
mistake 'n != whole && o->below(' 'false && o->below(' "a part of a piece written without the rest read"
mistake 'o->spare : o->taken + 1, next = 0;' 'o->spare : o->taken + (o->taken == 0), next = 0;' "two pieces in one memory"
mistake 'if (n != whole && o->below(o->ctx, start, m, whole) != 0) {' 'o->map[piece] = number; if (n != whole && o->below(o->ctx, start, m, whole) != 0) {' "a piece kept whose read failed"
mistake 'o->size - start < OVL_PIECE ? o->size - start : OVL_PIECE' 'OVL_PIECE' "the last piece read past the disk's end"
mistake 'while (n < len && o->map[++piece] == 0)' 'while (n < len && ++piece)' "written pieces passed over in a long read"
mistake 'o->slabs < o->slabs_max ?' 'true ?' "no limit"
mistake 'offset <= o->size && len <= o->size - offset' 'offset + len <= o->size' "a sum that wraps"
mistake 'memcpy(to, m + in, (size_t)n);' 'memcpy(to, m, (size_t)n);' "the place in the piece lost"
mistake '>> OVL_FREE_SHIFT == 0xf)' '>> OVL_FREE_SHIFT != 0)' "a piece freed with its first block"
mistake 'o->map[piece] &= ~overlay_quarters(in, in + (uint32_t)n, false);' '' "a block written again still counted as free"
mistake 'in + (uint32_t)n, true);' 'in + (uint32_t)n, false);' "a part of a block freed as the whole of it"
mistake 'memcpy(m, &next, sizeof(next));' '' "the list of free memory lost by a failed read"
mistake 'o->spare = next;' 'o->spare = 0;' "free memory lost"
mistake 'o->map[piece] = 0;' '' "freed memory still read"
mistake 'may = all - all / 8;' 'may = all;' "nothing kept for the journal"
mistake 'o->used >= may ? 0 : (may - o->used)' '(may - o->used)' "no room said as very much"
mistake '(may - o->used) * OVL_PIECE' '(may - o->taken) * OVL_PIECE' "freed memory not counted as room"
echo "overlay-test: $n mistakes caught"
