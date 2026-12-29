#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The camera frame worker's arithmetic (userland/src/camera_pace.h: ticks as microseconds, cam_pace's steps,
# cam_idle_stop's count; the header, read() failure, zoom and output decisions worker() was taken apart around) on this
# machine: tools/camera_pace_test.c built against it under the address and undefined-behaviour sanitizers, and run. The
# header is plain C. And seven broken copies of the header, each one decision changed, must each fail the test.
# usage: tools/camera-pace-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I userland/src \
	    tools/camera_pace_test.c -o "$2"
}
build userland/src "$tmp/camera_pace_test"
"$tmp/camera_pace_test"
bad=0
for v in page size eagain tele lens first still; do
	case $v in
	page)   from='header_bytes > 4096'; to='header_bytes > 4095' ;;                 # a header of a whole page refused
	size)   from='(64u << 20)'; to='(64u << 19)' ;;                                 # frames of 32 to 64 MB refused
	eagain) from='err == EAGAIN ? 0 : 1'; to='err == EINTR ? 0 : 1' ;;              # EAGAIN counted toward the five
	tele)   from='zoom \/ tele_lens < 1 ? 1'; to='zoom \/ tele_lens < 1 ? 0' ;;       # the telephoto's zoom under 1
	lens)   from='\*lens_zoom = 0;'; to='*lens_zoom = 1;' ;;                        # the wide camera's lens zoom 1, not 0
	first)  from='enabled || i == 0'; to='enabled || i == 1' ;;                    # the second output, not the first, always given
	still)  from='return still || picture;'; to='return picture;' ;;                # the photograph thinned out by cam_pace
	esac
	mkdir -p "$tmp/$v"
	sed "s/$from/$to/" userland/src/camera_pace.h > "$tmp/$v/camera_pace.h"
	if cmp -s userland/src/camera_pace.h "$tmp/$v/camera_pace.h"; then
		echo "camera-pace-test: the broken copy '$v' did not apply (the header changed?)"
		bad=1
		continue
	fi
	if ! build "$tmp/$v" "$tmp/$v/t" > "$tmp/$v/cc" 2>&1; then
		echo "camera-pace-test: the broken copy '$v' did not build"
		bad=1
		continue
	fi
	if timeout 60 "$tmp/$v/t" > "$tmp/$v/out" 2>&1; then
		echo "camera-pace-test: the broken copy '$v' PASSED"
		bad=1
	else
		echo "camera-pace-test: broken copy '$v' caught: $(grep -m1 FAIL "$tmp/$v/out" | cut -c1-100)"
	fi
done
exit $bad
