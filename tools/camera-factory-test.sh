#!/bin/sh
# SPDX-License-Identifier: MIT-0
# A camera module's factory measurements on their way into the picture (userland/src/camera_factory.c: the white balance's
# lights, the lens shading, and whether the raw frames have that shading at all) on this machine: tools/camera_factory_test.c
# built with the ISP under the address and undefined-behaviour sanitizers and run on modules and scenes made up there; then
# with one mistake in each copy, and every one has to fail.
# usage: tools/camera-factory-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp userland/src/camera_factory.[ch] userland/src/camera_sensor.[ch] userland/src/camera_isp.[ch] userland/src/camera_loops.c userland/src/hakios.camera.h \
    drivers/camera/lga/*/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
F="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $F -I "$tmp/good" -c "$tmp/good/camera_isp.c" -o "$tmp/isp.o"
cc $F -I "$tmp/good" -c "$tmp/good/camera_sensor.c" -o "$tmp/sensor.o"
cc $F -I "$tmp/good" -c "$tmp/good/camera_loops.c" -o "$tmp/loops.o"
build() {       # build <folder> <output> <more>
	cc $F $3 -I "$1" tools/camera_factory_test.c "$1/camera_factory.c" "$tmp/isp.o" "$tmp/sensor.o" "$tmp/loops.o" -lm -o "$2"
}
build "$tmp/good" "$tmp/test"
"$tmp/test"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/camera_factory.c" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("camera-factory-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad/test" -w
	if timeout 60 "$tmp/bad/test" >/dev/null 2>&1; then
		echo "camera-factory-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "camera-factory-test: caught: $3"
}
mistake 'by[k][c] < AGREE && by[k][c] > 1 / AGREE' 'by[k][c] < 100' 'a light believed however far off'
mistake 'const int k = at < 1 / kelvin[1] ? 0 : 1;' 'const int k = 0;' 'the third light forgotten'
mistake 'u = u < 0 ? 0 : u > 1 ? 1 : u;' '' 'the lights carried on past what was measured'
mistake 'white[k][c] / 1024.0f / model' 'model * 1024.0f / white[k][c]' "the module's light upside down"
mistake 'c->grid_is == 1 ? g[i] : 1 / g[i]' 'g[i]' 'a gain taken for brightness'
mistake 'best / g[i] < MOST_GAIN ? best / g[i] : MOST_GAIN' 'g[i] / best' 'the corners darkened more'
mistake 'f->width * 3 < c->whole_width * 2 ? 2 : 1' '1' 'a half-size frame taken for the middle quarter'
mistake '0.5f + part_x * (' '0.5f + 1 * (' 'a cut picture under the whole grid'
mistake 'part_x <= 1.001f && part_y <= 1.001f && part_x > 0.5f && part_y > 0.5f' 'part_x > 0' 'a grid of another picture'
mistake 't->ccm.light[0].v[i] = all + 9 * i;' '' 'matrices in memory that was given back'
mistake 'x = -logf(gain)' 'x = logf(gain)' 'the raw answer the wrong way round'
mistake 'v > 960 || v < f->black + 4' '0' 'white and black asked too'
mistake 'n < POINTS * 3 / 4 || ' '' 'half a frame asked'
mistake 'change < 0.1f * POINTS' '0' 'one view asked again and again'
mistake ' + 0.15 * 0.15' '' 'a single wall enough'
mistake 's->sum += slope / doubt;' 's->sum += slope;' 'streets as good as walls'
mistake 'f->bayer == 0 || f->bayer == 3 ? 1 : 0' '0' 'red taken for green'
mistake 's->judged = true;' '' 'said again and again'
echo "camera-factory-test: $n mistakes, all caught"
