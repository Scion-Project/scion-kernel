#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/camera/h264-avcc-test.sh: h264_avcc.h and camera_film.h (what the S9's camera makes of the video block's stream,
# and of a film) on this machine under the address and undefined-behaviour sanitizers; then with one rule broken at a time,
# each of which has to fail.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/m"

run() { # the headers' directory, the warnings
	cc -O1 -g $2 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -x c "$tmp/test.c" -o "$tmp/t" || return 2
	"$tmp/t"
}
cp "$HERE/h264_avcc_test.c" "$tmp/test.c"
run "$HERE" "-Wall -Wextra -Werror"

caught=0
while IFS='~' read -r name file expr; do
	[ -n "$name" ] || continue
	cp "$HERE/h264_avcc.h" "$HERE/camera_film.h" "$tmp/m/"
	sed "$expr" "$HERE/$file" > "$tmp/m/$file"
	if cmp -s "$HERE/$file" "$tmp/m/$file"; then echo "h264-avcc-test: '$name' changed nothing"; exit 1; fi
	set +e; run "$tmp/m" -w > "$tmp/log" 2>&1; status=$?; set -e
	[ $status != 2 ] || { cat "$tmp/log"; echo "h264-avcc-test: '$name' does not compile"; exit 1; }
	[ $status != 0 ] || { echo "h264-avcc-test: NOT CAUGHT: $name"; exit 1; }
	caught=$((caught + 1))
done <<'BROKEN'
one zero is a start code~h264_avcc.h~s/if (s\[at\] == 0 \&\& s\[at + 1\] == 0) {/if (s[at + 1] == 0) {/
the zeros behind a unit kept~h264_avcc.h~s/while (end > \*from \&\& s\[end - 1\] == 0) {/while (0) {/
parameter sets left in a picture~h264_avcc.h~s/kind == H264_NAL_SPS || //
the length's room not counted~h264_avcc.h~s/if (room - n < 4 || size > room - n - 4) {/if (size > room - n) {/
half a picture given~h264_avcc.h~s/^			return 0;$/			return n;/
a set's length in one byte~h264_avcc.h~s/out\[n++\] = (uint8_t)(size >> 8);$/out[n++] = 0;/
a short sequence set taken~h264_avcc.h~s/sps_n < 4 || //
the record's room not looked at~h264_avcc.h~s/ || sps_n + pps_n > room - 15) {/) {/
high without its tail~h264_avcc.h~s/if (header\[sps + 1\] == 100) {/if (0) {/
an upright film laid down~camera_film.h~s/\*to_width = width >= height ?/*to_width = 1 ?/
small films made large~camera_film.h~s/ || (long long)width \* height < .*) {$/) {/
the recording's stop left out~camera_film.h~s/!marked \&\& //
pictures left out while the chip encodes~camera_film.h~s/!block_encodes \&\& //
the clocks' distance taken for lateness~camera_film.h~s/offset - c->least > CAMERA_FILM_LATE/offset > CAMERA_FILM_LATE/
the next film late from its start~camera_film.h~s/ || offset - c->before > CAMERA_FILM_JUMP//
a clock gone back~camera_film.h~s/^	c->before = offset;$//
BROKEN
echo "h264-avcc-test: all of it holds, and each of the $caught variants broken on purpose was caught"
