#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The frames iOS reads of the Pixel 10's cameras (drivers/camera/lga/live/hakios.lga_cam_view.h: sizes, half-size frames, the
# order of the colours, which exposure a frame has) on this machine: tools/lga_cam_live_test.c built against it under the
# address and undefined-behaviour sanitizers and run; then against copies with one mistake in each, and every one has to fail.
# usage: tools/lga-cam-live-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp drivers/camera/lga/*.h drivers/camera/lga/*/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_cam_live_test.c -o "$2"
}
build "$tmp/good" "$tmp/lga_cam_live_test"
"$tmp/lga_cam_live_test"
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
    sys.exit("lga-cam-live-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad/test"
	if timeout 60 "$tmp/bad/test" >/dev/null 2>&1; then
		echo "lga-cam-live-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "lga-cam-live-test: caught: $4"
}
V=hakios.lga_cam_view.h
mistake $V 'which == 2 ? LGA_CAM_FRONT' 'which == 2 ? LGA_CAM_TELE' 'the front camera another one'
mistake $V 'if (!half && m->width > LGA_CAM_VIEW_WIDE) {' 'if (0) {' 'a line too wide for the reader'
mistake $V '>> shift & 0x03ff03ff03ff03ffULL' '>> shift' "a neighbour's bits in a sample"
mistake $V '(b + (b >> 32)) << 32' '(b + (b >> 16)) << 32' 'the wrong neighbours added'
mistake $V ' + 0x0002000200020002ULL' '' 'rounded down'
mistake $V 'y / 2 * 4 + (y & 1)' 'y * 2' 'lines of other colours mixed'
mistake $V 'line + 2 * (uint64_t)stride' 'line + (uint64_t)stride' 'the line below, not the next of its colour'
mistake $V 'j->shift < 0 || j->untouched != 0' 'j->shift < 0' 'an unwritten line taken for a colour'
mistake $V '(j->mean[red ^ 2] - j->mean[blue]) >> j->shift < 16 ||' '' 'blue beside red'
mistake $V ' >> j->shift > 16) {' ' >> j->shift > 1600) {' 'a picture taken for a flat colour'
mistake $V '(j->mean[red ^ 1] - j->mean[red ^ 2]) >> j->shift < 16 ||' '' 'greens that cannot be told apart'
mistake $V 'number + 1 + LGA_CAM_EXPOSURE_LATE' 'number + 1' 'an exposure believed too early'
mistake $V 'number >= a->from' 'number == a->from' 'an exposure missed with its frame'
echo "lga-cam-live-test: $n mistakes, all caught"
