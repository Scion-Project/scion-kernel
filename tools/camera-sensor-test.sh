#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's cameras' colours (userland/src/camera_sensor.c: the published matrices of each camera, made what the software
# ISP takes) on this machine: tools/camera_sensor_test.c built with camera_isp.c under the address and undefined-behaviour
# sanitizers and run, against tuning files tools/camtuning-dng.py made of the same numbers by arithmetic of its own; then with
# one mistake in each copy, and every one has to fail.
# usage: tools/camera-sensor-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good" "$tmp/files"
cp userland/src/camera_sensor.[ch] userland/src/camera_isp.[ch] userland/src/camera_loops.c userland/src/hakios.camera.h "$tmp/good/"
python3 tools/camera_sensor_files.py userland/src/camera_sensor.h "$tmp/files"
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$tmp/good" -c userland/src/camera_isp.c -o "$tmp/isp.o"
build() {       # build <folder> <output> [camera_isp.o]
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/camera_sensor_test.c \
	    "$1/camera_sensor.c" "$1/camera_loops.c" "${3:-$tmp/isp.o}" -lm -o "$2"
}
build "$tmp/good" "$tmp/test"
"$tmp/test" "$tmp/files"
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
    sys.exit("camera-sensor-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	isp=$tmp/isp.o
	if [ "$1" = camera_isp.c ]; then
		isp=$tmp/bad/isp.o
		cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I "$tmp/bad" -c "$tmp/bad/camera_isp.c" -o "$isp"
	fi
	build "$tmp/bad" "$tmp/bad/test" "$isp"
	if timeout 60 "$tmp/bad/test" "$tmp/files" >/dev/null 2>&1; then
		echo "camera-sensor-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "camera-sensor-test: caught: $4"
}
C=camera_sensor.c H=camera_sensor.h
mistake $C ' && f->sensor == camera_sensors[i].sensor' '' "the front camera's colours for the telephoto"
mistake $C 'f->reserved[CAMERA_MODEL] == camera_sensors[i].model && ' '' "a row for the Galaxy S9's cameras"
mistake $H '{ 0x0712, 3, "imx712"' '{ 0x0712, 3, "gn8"' "another sensor's file"
mistake $H '1.0230f, -0.4678f' '1.0230f, 0.4678f' 'a sign lost in the table'
mistake $C 'lamp * s->lamp[i] + (1 - lamp) * s->day[i]' 'lamp * s->day[i] + (1 - lamp) * s->lamp[i]' "daylight's matrix for a lamp"
mistake $C 'lamp = lamp < 0 ? 0 : lamp > 1 ? 1 : lamp;' '' 'the matrices carried on past what was measured'
mistake $C '1 / kelvin - 1 / CAMERA_DAY_K' 'CAMERA_DAY_K - kelvin' 'mixed by something else than one over the temperature'
mistake $C '*blue = rgb[2] / rgb[1];' '*blue = rgb[1] / rgb[2];' "blue's gain for its level"
mistake $C 'from_camera[i] *= rgb[i % 3];' 'from_camera[i] *= rgb[i / 3];' 'the white balance undone in the rows'
mistake $C 'a[i] *= is[i / 3] / was[i / 3];' '' "a lamp's white left yellow"
mistake $C 'times(a, cones, from_camera);' 'times(a, from_camera, cones);' 'a product the wrong way round'
mistake $C 'out[3] = c1 / d;' 'out[3] = c2 / d;' 'a cofactor in the wrong place'
mistake $C '(t - 4000) / 1000' '0' 'a step from lamps to daylight'
mistake $C '{ 2856, 3400, 4000, 5000, 6504, 7500 }' '{ 7500, 6504, 5000, 4000, 3400, 2856 }' "the matrices' lights not ascending"
mistake $C '12000, 9000, 7500, 6504, 5500' '6504, 9000, 7500, 12000, 5500' 'the lights out of order'
mistake camera_isp.c 'if (t->lsc.lights == 0) {' 'if (0) {' 'a lens shading taken from nowhere'
mistake camera_isp.c '(n == 0 && floats == 9)' 'n == 0' 'a tuning of colours alone refused'
echo "camera-sensor-test: $n mistakes, all caught"
