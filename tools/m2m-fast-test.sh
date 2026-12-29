#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The memory-to-memory scaler's fast way (drivers/media/m2m/hakios.m2m_fast.h) gives the plain one's bytes: under the
# address and undefined-behaviour sanitizers, then every broken variant of the header, which must fail. On a machine without
# Advanced SIMD the intrinsics are tools/m2m/neon_by_hand.h's.
# usage: tools/m2m-fast-test.sh
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # $1 = a tree with drivers/media/m2m and tools/m2m, $2 = the binary
	${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	    "$1/tools/m2m/m2m_fast_test.c" -o "$2"
}
build "$R" "$tmp/t"
"$tmp/t"
n=0; caught=0
while IFS='@' read -r from to; do
	[ -n "$from" ] || continue
	n=$((n + 1)); m=$tmp/m$n
	mkdir -p "$m/drivers/media" "$m/tools"
	cp -R "$R/drivers/media/m2m" "$m/drivers/media/m2m"
	cp -R "$R/tools/m2m" "$m/tools/m2m"
	f=drivers/media/m2m/hakios.m2m_fast.h
	sed "s@$from@$to@" "$R/$f" > "$m/$f"
	if cmp -s "$R/$f" "$m/$f"; then echo "variant $n: '$from' not found"; exit 1; fi
	if ! build "$m" "$m/t" 2> "$m/err"; then echo "variant $n ($from -> $to) does not build:"; cat "$m/err"; exit 1; fi
	if timeout 60 "$m/t" 1500 > "$m/out" 2>&1; then echo "variant $n ($from -> $to): NOT caught"; else caught=$((caught + 1)); fi
	rm -rf "$m"
done <<'VARIANTS'
w->held\[slot\] != row@w->held[slot] < 0
^#define M2M_RING .*@#define M2M_RING 1u
lo + 16 <= row_bytes ? lo : row_bytes - 16@lo
lo + 32 <= row_bytes ? lo : row_bytes - 32@lo
hi - b16 < 16@hi - b16 < 17
hi - b32 < 32@hi - b32 < 33
x0 + 1, g->lo_x@x0, g->lo_x
floor32(y) + 1@floor32(y)
fy == 0 ? h0@fy < 2 ? h0
vrshrn_n_u16(v, 8)@vrshrn_n_u16(v, 7)
/ n + 128) >> 8) + 128@/ n) >> 8) + 128
w->straight &= tf\[e\] == 0 &&@w->straight \&=
tf\[e\] == 0 && ta\[e\] == ta\[0\] + e@tf[e] == 0
if (w.straight && fy == 0)@if (w.straight)
b = vzip1q_u8(r15, r37)@b = vzip1q_u8(r37, r15)
c = vzip_u16(a.val\[0\], b.val\[0\])@c = vzip_u16(b.val[0], a.val[0])
q + b <= n && p@p
aside == M2M_TURN - 1 || l@l
first ? v@!first ? v
g->nx != 1, fy@0, fy
M2M_FREE(w.mem, w.total);@if (w.mem == NULL) { M2M_FREE(w.mem, w.total); }
VARIANTS
[ "$caught" -eq "$n" ] || { echo "m2m-fast-test: $caught of $n broken variants caught"; exit 1; }
echo "m2m-fast-test: $caught broken variants caught"
