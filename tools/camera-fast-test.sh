#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The software ISP's quick pictures (userland/src/camera_fast.c) on this machine: tools/camera_fast_test.c built with them under
# the address and undefined-behaviour sanitizers and run, on a PC with the few NEON functions they use written out in C
# (tools/neon/arm_neon.h); then with one mistake in each copy, and every one has to fail.
# usage: tools/camera-fast-test.sh [quick | bench]
#   quick: without the mistakes
#   bench: how long a picture takes on this machine, which has to be an Arm one for its numbers to mean anything
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp userland/src/camera_fast.[ch] userland/src/camera_clean.[ch] userland/src/camera_isp.[ch] userland/src/hakios.camera.h "$tmp/good/"
F="-g -Wall -Wextra -Werror -ffp-contract=off"
case $(uname -m) in
arm64 | aarch64) ;;
*) F="$F -DCAMERA_FAST_NEON -I tools/neon" ;;
esac
if [ "$1" = bench ]; then
	cc -O2 $F -I "$tmp/good" tools/camera_fast_test.c "$tmp/good/camera_fast.c" "$tmp/good/camera_clean.c" "$tmp/good/camera_isp.c" -lm -o "$tmp/bench"
	"$tmp/bench" bench
	exit 0
fi
F="-O1 $F -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $F -I "$tmp/good" -c "$tmp/good/camera_isp.c" -o "$tmp/isp.o"
cc $F -I "$tmp/good" -c "$tmp/good/camera_clean.c" -o "$tmp/clean.o"
cc $F -I "$tmp/good" -O2 -c tools/camera_fast_test.c -o "$tmp/test.o"
build() {       # build <folder> <output>
	cc $F -I "$1" "$tmp/test.o" "$1/camera_fast.c" "$tmp/clean.o" "$tmp/isp.o" -lm -o "$2"
}
build "$tmp/good" "$tmp/test"
"$tmp/test"
[ "$1" != quick ] || exit 0

# a mistake has to show in the picture, not only in the checksum
n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/camera_fast.c" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("camera-fast-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad-test"
	if timeout 60 "$tmp/bad-test" first > "$tmp/out" 2>&1 || ! grep -v 'one sum' "$tmp/out" | grep -q 'FAIL\|Sanitizer\|runtime error'; then
		echo "camera-fast-test: NOT CAUGHT: $3"
		exit 1
	fi
	echo "camera-fast-test: caught: $3"
	rm -rf "$tmp/bad" "$tmp/bad-test"
}
mistake '9, 9, 9, 9, 10, 10' '4, 4, 4, 4, 10, 10' "one group's low bits another's"
mistake 'const uint8x16_t a = vld1q_u8(p), b = vld1q_u8(p + 4)' 'const uint8x16_t a = vld1q_u8(p), b = vld1q_u8(p + 5)' "the second half from a byte too far"
mistake 'vaddq_s16(site[r ^ 1], site[b ^ 1])' 'vaddq_s16(site[r ^ 1], site[r ^ 1])' "one of the two greens twice"
mistake 'vrhaddq_s16(b.val[0], b.val[1])' 'vrhaddq_s16(b.val[0], b.val[0])' "cells together from three of four"
mistake 'line > 0 ? line - 1 : 1' 'line > 0 ? line - 1 : 0' "the line above the first the wrong colours"
mistake 'row[i][-1] = row[i][1];' 'row[i][-1] = row[i][0];' "the column before the first the wrong colour"
mistake 'row[i][last + 1] = row[i][last - 1];' 'row[i][last + 1] = 0;' "nothing after the last column"
mistake 'own ? vmvnq_u16(vld1q_u16(odd)) : vld1q_u16(odd)' 'own ? vld1q_u16(odd) : vmvnq_u16(vld1q_u16(odd))' "green where red and blue are"
mistake 'vshlq_n_s16(vaddq_s16(sides, ends), 2)' 'vshlq_n_s16(vaddq_s16(sides, sides), 2)' "green from the sides alone"
mistake 'if (p->at != (int32_t)line) {' 'if (p->at < 0) {' "the first lines for all"
mistake 'w->isp->turned ? w->height - 1 - line : line' 'line' "a turned picture turned one way only"
mistake 'w->isp->turned ? w->width - 1 - to : to' 'to' "a turned picture turned the other way only"
mistake 'gain = vaddq_s16(above, vqrdmulhq_s16(vsubq_s16(below, above), shade))' 'gain = vaddq_s16(above, vqrdmulhq_s16(vsubq_s16(above, below), shade))' "the shading away from the next line, not towards it"
mistake '&& w->gain_at != first' '&& w->gain_at < 0' "the shading's first lines for all"
mistake 'LUT_WHITE * least * isp->digital' 'LUT_WHITE * (least + 1) * isp->digital' "the cut not at the least-gained colour"
mistake 'vqrshrun_n_s32(lo, 12)' 'vqrshrun_n_s32(lo, 11)' "half a picture twice as bright"
mistake '(w->width & 1) != 0' 'w->width == 1' "an odd last column's neighbour another's"
mistake 'cw >> (w->level + 1) >= w->width' 'cw >> w->level >= w->width' "too many cells together"
mistake 'scale * ch / w->height' 'scale * cw / w->width * 1.004f' "the lines not quite in place"
mistake 'chroma(sum[2], sum[0], sum[1], k[5], k[3], k[4])' 'chroma(sum[0], sum[1], sum[2], k[5], k[3], k[4])' "Cb from red"
mistake 'video_range ? 16u << 16 : 0' 'video_range ? 0u : 0' "black at 0 in both ranges"
mistake 'right[k] - e->base > 15' 'right[k] - e->base > 31' "black pixels in a very small picture"
mistake 'const size_t wide = w->f->width + 2 * PAD' 'const size_t wide = w->f->width / 2 + 2 * PAD' "lines too short"
echo "camera-fast-test: $n mistakes, all caught"
