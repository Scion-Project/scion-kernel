#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The pictures the S9's video decoder library gives out (tools/ios27/video/mfc27_frames.h): how long each stays held, and
# the copy; tools/mfc_frames_test.c built under the address and undefined-behaviour sanitizers, and run. Then variants of
# the header broken on purpose, each of which the test must fail.
# usage: tools/mfc-frames-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
H=tools/ios27/video/mfc27_frames.h
build() {
	${CC:-cc} -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all "$@"
}
build -Itools tools/mfc_frames_test.c -o "$tmp/test"
"$tmp/test"
mkdir -p "$tmp/ios27/video"
cp tools/mfc_frames_test.c "$tmp/mfc_frames_test.c"
n=0
broken() {
	sed "$1" "$H" > "$tmp/ios27/video/mfc27_frames.h"
	if cmp -s "$H" "$tmp/ios27/video/mfc27_frames.h"; then
		echo "mfc-frames-test: the variant '$1' changes nothing"; exit 1
	fi
	if build -w "$tmp/mfc_frames_test.c" -o "$tmp/broken" 2>"$tmp/log" && timeout 60 "$tmp/broken" >"$tmp/log" 2>&1; then
		echo "mfc-frames-test: the variant '$1' passes"; exit 1
	fi
	n=$((n + 1))
}
broken 's/HELD_MOST         20u/HELD_MOST         6u/'
broken 's/64u << 20/60u << 20/'
broken 's/fit < MFC27_HELD_LEAST ? MFC27_HELD_LEAST/fit < 1 ? 1/'
broken 's/height \* 3 \/ 2/height/'
broken 's/(h->at + 1) % h->count/(h->at + 1) % (h->count - 1)/'
broken 's/(h->at + 1) % h->count/0/'
broken 's/oldest = h->frame\[h->at\];/oldest = frame;/'
broken 's/h->count == 0 || //'
broken 's/ || h->count > MFC27_HELD_MOST//'
broken 's/width \* (i + 1)/width/'
broken 's/ || to\[i\].height != from\[i\].height//'
broken 's/to\[i\].width != from\[i\].width || //'
broken 's/bytes > to\[i\].row || //'
broken 's/ || bytes > from\[i\].row//'
broken 's/to\[i\].base == NULL || //'
broken 's/ || from\[i\].height == 0//'
broken 's/from\[i\].width == 0 || //'
broken 's/to\[i\].row == bytes && //'
broken 's/bytes && from\[i\].row == bytes/bytes/'
broken 's/y \* to\[i\].row/y * from[i].row/'
echo "mfc-frames-test: $n variants broken on purpose, each caught"
