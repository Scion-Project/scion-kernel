#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The software ISP's exposure and white balance (userland/src/camera_loops.c) on this machine: tools/camera_loops_test.c built
# with them, the ISP and the Pixel 10's sensors' limits under the address and undefined-behaviour sanitizers and run; then with
# one mistake in each copy, and every one has to fail.
# usage: tools/camera-loops-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp userland/src/camera_loops.c userland/src/camera_sensor.[ch] userland/src/camera_isp.[ch] userland/src/hakios.camera.h \
    drivers/camera/lga/*/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
# (no fused multiply-add: the fingerprint of what the loops ask for is of plain floats, and arm64 has the fused ones by default)
F="-O1 -g -ffp-contract=off -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $F -I "$tmp/good" -c "$tmp/good/camera_isp.c" -o "$tmp/isp.o"
build() {       # build <folder> <output> <more>
	cc $F $3 -I "$1" tools/camera_loops_test.c "$1/camera_loops.c" "$1/camera_sensor.c" "$tmp/isp.o" -lm -o "$2"
}
build "$tmp/good" "$tmp/test"
"$tmp/test"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("camera-loops-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad-test" -w
	if timeout 60 "$tmp/bad-test" > "$tmp/out" 2>&1; then
		echo "camera-loops-test: NOT CAUGHT: $4"
		exit 1
	fi
	echo "camera-loops-test: caught: $4"
	rm -rf "$tmp/bad" "$tmp/bad-test"
}
L=camera_loops.c T=camera_sensor.h
mistake $L '.lines_least = 4, .gain_first = 16' '.lines_least = 5, .gain_first = 16' "the usual camera's shortest exposure another"
mistake $L '.near = 0, .patience = 0' '.near = 0.02f, .patience = 0' "the usual camera's gain taken when it is only near"
mistake $L '.near = 0, .patience = 0' '.near = 0, .patience = 30' "the usual camera asked again"
mistake $L 'isp->loops != NULL ? isp->loops' 'isp->wb[1] > 2 ? isp->loops' "every sensor the usual one"
mistake $L 'want < l->lines_least ? l->lines_least :' 'want < 4 ? 4 :' "an exposure the main camera cannot take"
mistake $L '(double)fast * l->gain_first' '(double)fast * 16' "the usual gain before longer frames"
mistake $L 'want / l->gain_first' 'want / 16' "longer frames from the usual gain"
mistake $L 'digital > l->digital_most ? l->digital_most' 'digital > 2 ? 2' "half the processor's gain"
mistake $L '++isp->asked_waited < l->patience' '++isp->asked_waited > 0' "waited for ever"
mistake $L 'r > l->red_most ? l->red_most' 'r > 4 ? 4' "the usual most of red"
mistake $L 'b < l->blue_least ? l->blue_least' 'b < 0.5f ? 0.5f' "the usual least of blue"
mistake $L '(blue[2] - kelvin) / (blue[2] - red[2])' '(kelvin - red[2]) / (blue[2] - red[2])' "the start at the wrong end"
mistake $L 'isp->wb[0] = 1 / expf(' 'isp->wb[0] = expf(' "the start's red upside down"
mistake $T '#define NEAR            (1 / 64.0f)' '#define NEAR            0' "a gain in steps never taken for what was asked"
mistake $T '.lines_least = 16, .gain_first = 44' '.lines_least = 4, .gain_first = 44' "the main camera's shortest exposure the others'"
mistake $T '.gain_first = 11' '.gain_first = 16' "the ultra-wide's noise forgotten"
mistake $T '{ 2.0e-4f, 1.2e-7f }' '{ 2.0e-4f, 1.2e-6f }' "a noise ten times off"
mistake $T '.red_most = 3.26f' '.red_most = 2.26f' "a limit in the way of daylight"
echo "camera-loops-test: $n mistakes, all caught"
