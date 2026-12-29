#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The noise taken out of the software ISP's quick pictures (userland/src/camera_clean.c, and camera_fast.c's part of it) on this
# machine: tools/camera_clean_test.c built with them under the address and undefined-behaviour sanitizers and run, on a PC with
# NEON written out in C (tools/neon/arm_neon.h); then with one mistake in each copy, and every one has to fail.
# usage: tools/camera-clean-test.sh [quick | bench]
#   quick: without the mistakes
#   bench: a whole frame's work on this machine, which has to be an Arm one for its numbers to mean anything
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp userland/src/camera_fast.[ch] userland/src/camera_clean.[ch] userland/src/camera_isp.[ch] userland/src/camera_loops.c \
    userland/src/camera_sensor.[ch] userland/src/hakios.camera.h "$tmp/good/"
F="-g -Wall -Wextra -Werror -ffp-contract=off"
case $(uname -m) in
arm64 | aarch64) ;;
*) F="$F -DCAMERA_FAST_NEON -I tools/neon" ;;
esac
if [ "$1" = bench ]; then
	cc -O2 $F -I "$tmp/good" tools/camera_clean_test.c "$tmp/good/"*.c -lm -o "$tmp/bench"
	"$tmp/bench" bench
	exit 0
fi
F="-O1 $F -fsanitize=address,undefined -fno-sanitize-recover=all"
for part in isp loops sensor; do
	cc $F -I "$tmp/good" -c "$tmp/good/camera_$part.c" -o "$tmp/$part.o"
done
cc $F -I "$tmp/good" -O2 -c tools/camera_clean_test.c -o "$tmp/test.o"
build() {       # build <folder> <output> <more>
	cc $F $3 -I "$1" "$tmp/test.o" "$1/camera_fast.c" "$1/camera_clean.c" "$tmp/isp.o" "$tmp/loops.o" "$tmp/sensor.o" -lm -o "$2"
}
build "$tmp/good" "$tmp/test"
"$tmp/test"
[ "$1" != quick ] || exit 0

# a mistake has to show in the picture, not only in the checksum
n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("camera-clean-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad-test" -w
	if timeout 60 "$tmp/bad-test" first > "$tmp/out" 2>&1 || ! grep -v 'one sum' "$tmp/out" | grep -q 'FAIL\|Sanitizer\|runtime error'; then
		echo "camera-clean-test: NOT CAUGHT: $4"
		exit 1
	fi
	echo "camera-clean-test: caught: $4"
	rm -rf "$tmp/bad" "$tmp/bad-test"
}
C=camera_clean.c F2=camera_fast.c
mistake $C 'isp->noise[0] * light / all * gain' 'isp->noise[0] * light / all' "a gain without its noise"
mistake $C '* all * all / (samples' '* all / (samples' "the white balance's gain forgotten in the noise"
mistake $C '/ (samples * (j == 1 ? 2 : 1))' '/ (j == 1 ? 2 : 1 + 0 * samples)' "as noisy as single samples"
mistake $C '1.055f / 2.4f * powf(light, 1 / 2.4f - 1)' '1.055f' "the curve's slope left out"
mistake $C 'fminf(3 * fmaxf(' 'fminf(1 * fmaxf(' "colours' noise under what it is"
mistake $C '4 * 2 * c->noise' '4 * 9 * c->noise' "edges taken for noise"
mistake $C 'vshrq_n_s16(small, 2)' 'small' "no noise taken out of Y"
mistake $C 'vqrdmulhq_s16(edge, sharpen)' 'vqrdmulhq_s16(small, sharpen)' "noise raised in place of edges"
mistake $C 'isp->soft ? 0 :' 'isp->soft ? 1 << 14 :' "edges raised against cam_clean=2"
mistake $C 'vqaddq_u8(most, past)' 'vdupq_n_u8(255)' "rims around edges"
mistake $C 'line[i] + x - 1)' 'line[i] + x)' "the pixel before left out"
mistake $C '{ -2, -2 }' '{ -2, -1 }' "a pixel of the sixteen another"
mistake $C 'vandq_u8(near, vrev16q_u8(near))' 'near' "Cb without a look at Cr"
mistake $C 'vtrn1q_u8(bright, bright)' 'bright' "Cr by the next pixel's brightness"
mistake $C 'vcombine_u8(vqrshrun_n_s16(lo, 4), vqrshrun_n_s16(hi, 4))' 'vcombine_u8(vqrshrun_n_s16(hi, 4), vqrshrun_n_s16(lo, 4))' "colours eight bytes off"
mistake $F2 '(int32_t)pair - 2 + i' '(int32_t)pair - 1 + i' "colours a line off"
mistake $F2 'pair < 0 ? 0 : pair > last ? last : pair' 'pair < 0 ? -pair : pair > last ? last : pair' "the lines above the first others"
mistake $F2 'y[0] = pair > 0 ? k->line[in[1]][1] : y[1]' 'y[0] = pair > 0 ? k->line[in[1]][0] : y[1]' "the line above two above"
mistake $F2 '2 * pair + 2 < w->height ? k->line[in[3]][0] : y[2]' 'k->line[in[3]][0]' "a line below the last"
mistake $F2 'w->out[2][-1 - i] = w->out[2][1 - i % 2]' 'w->out[2][-1 - i] = w->out[2][i % 2]' "Cb for Cr before the first"
mistake $F2 'if (k->at[in] == pair) {' 'if (k->at[in] >= 0) {' "the first lines for all"
mistake $F2 'fminf(8 + 8 *' 'fminf(16 + 0 *' "the corners' noise as the middle's"
mistake $F2 '(3 * PAIRS + 3) * line' '(3 * PAIRS + 1) * line' "too little memory"
echo "camera-clean-test: $n mistakes, all caught"
