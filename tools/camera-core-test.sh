#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The camera core every phone's camera driver sits behind (drivers/camera/core: the ring of frames, /dev/hakios-camera) on
# this machine: tools/camera_core_test.c built with it under the address and undefined-behaviour sanitizers, against a back end
# made there and tools/camera-seq's stub of XNU. Then the same test against copies with one mistake in each: every one has to
# fail, or the test would not have caught that mistake.
# usage: tools/camera-core-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/inc/sys"
cp userland/src/hakios.camera.h socs/exynos9810/include/hakios.exynos9810_soc.h "$tmp/inc/sys/"
build() {       # build <the core's directory> <output>
	cc -O1 -g -std=gnu11 -Wall -Wno-unused -Wno-unknown-pragmas -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I "$tmp/inc" \
	    -I tools/camera-seq/stub -I drivers/core tools/camera_core_test.c "$1"/*.c -o "$2"
}
build drivers/camera/core "$tmp/camera_core_test"
"$tmp/camera_core_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -R drivers/camera/core "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("camera-core-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" 2>"$tmp/m$n/log" || { cat "$tmp/m$n/log" >&2; exit 1; }
	if timeout 20 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "camera-core-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "camera-core-test: caught: $4"
}
F=hakios.camera_frame.h N=hakios.camera_node.c R=hakios.camera_ring.c
mistake $F 'dst[o + k] = (uint8_t)(v >> 2);' 'dst[o + k] = (uint8_t)v;' 'the low bits of a pixel taken for its high ones'
mistake $F 'low |= (v & 3) << (2 * k);' 'low |= (v & 3) << (6 - 2 * k);' 'the low bits in the order of MIPI turned round'
mistake $F 'mirror ? w - 1 - (x + k) : x + k' 'mirror ? w - (x + k) : x + k' 'a mirrored line one pixel off'
mistake $F 'return (bayer ^ turn) & 3;' 'return bayer & 3;' 'the colour order kept through a turn'
mistake $F 'newest >= mine + slots ||' 'newest > mine + slots ||' 'a slot written over by one whole frame given'
mistake $F 'newest == mine + slots - 1 && since_newest > frame_time' 'false' 'a slot written over a frame time ago given'
mistake $F '&& since_newest > frame_time)' ')' 'every slow read refused'
mistake $N 'ring.failed = false;' '' 'a failed stream never tried again'
mistake $N 'hakios_dev_open_check(HAKIOS_CAMERA_DEVICE, backend->programs) != 0' 'false' 'the node open to any program under hakios_dev_strict'
mistake $N 'if (backend->over()) {' 'if (false) {' 'the node opened after the run'
mistake $N 'ring.newest <= ring.given' 'false' 'a frame given twice'
mistake $N 'ring.given = ring.newest;' 'ring.given++;' 'an old frame number remembered as the one given'
mistake $N '(ring.running ? running : up)' 'running' 'a second for a camera that is coming up'
mistake $N 'px->turn & CAM_TURN_FLIP ? h - 1 - y : y' 'px->turn & CAM_TURN_FLIP ? h - y : y' 'a turned frame one line off'
mistake $N 'MIN((user_ssize_t)f->stride, uio_resid(uio))' 'f->stride' 'more of a line than the buffer has room for'
mistake $N 'if (f.width > CAM_LINE_PIXELS) {' 'if (false) {' 'a line wider than the buffers'
mistake $N '	ring.readers--;
' '' 'a reader that never leaves'
mistake $N '&& !backend->still_good(px.mark)' '&& !backend->still_good(0)' 'the mark not given back'
mistake $N 'if (error == 0 && node_lapped(&f)) {' 'if (false) {' 'the ring never looked at after the copy'
mistake $N 'ring.manual = c.a != 0;' 'ring.manual = true;' 'no lines taken for an exposure'
mistake $N '		error = EINVAL;' '		error = 0;' 'an unknown command taken'
mistake $N '	if (major < 0 || devfs_make_node(' '	if (major < 0 && devfs_make_node(' 'a node that was not made counted as made'
mistake $R '	ring.manual_pending = false;
' '' 'an exposure set again at every frame'
mistake $R 'mach_absolute_time() <= ring.manual_until' 'mach_absolute_time() > ring.manual_until' 'the exposure given up while it is asked'
mistake $R '	ring.manual = false;
' '' 'the auto-exposure never back'
mistake $R 'while (ring.readers != 0) {' 'while (false) {' 'the stream torn down under a reader'
mistake $R 'ring.newest_slot = -1;          /*' '/*' 'an old stream frame given'
mistake $R 'return !ring.failed && ring.open &&' 'return ring.open &&' 'a failed stream started over and over'
mistake $R 'return !ring.failed && ring.open &&' 'return !ring.failed &&' 'the camera on with the node closed'
mistake $R '	ring.failed = true;
' '' 'a failure readers never hear of'
echo "camera-core-test: $n mistakes, all caught"
