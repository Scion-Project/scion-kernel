#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The S9's software HEVC encoder's core (tools/ios27/hevcenc/hevcenc_core.c, under the phone's 'hvc1' VideoToolbox encoder)
# on this machine: kvazaar fetched at its pinned commit and built (tools/ios27/hevcenc/kvazaar.sh), tools/hevcenc_test.c
# built against the core (with the address and undefined-behaviour sanitizers on Linux) and run: pictures encoded,
# decoded back by ffmpeg, compared against stated PSNR bars. Then the core broken on purpose, one way at a time; every
# broken one must fail the test. Skips, saying so, without cmake, ffmpeg or network (kvazaar's archive).
# usage: tools/hevcenc-test.sh   (on a Mac: CC="xcrun --sdk macosx clang", Xcode's compiler and SDK)
set -e
cd "$(dirname "$0")/.."
for tool in cmake ffmpeg curl; do
	command -v $tool > /dev/null || { echo "hevcenc-test: SKIPPED: no $tool"; exit 0; }
done
tmp=$(mktemp -d)
trap '[ -n "${KEEP:-}" ] || rm -rf "$tmp"' EXIT
if ! sh tools/ios27/hevcenc/kvazaar.sh host "$tmp/kvz" > "$tmp/kvz.log" 2>&1; then
	if grep -q 'could not download\|no kvazaar archive' "$tmp/kvz.log"; then
		cat "$tmp/kvz.log"; echo "hevcenc-test: SKIPPED: kvazaar's archive could not be fetched"; exit 0
	fi
	cat "$tmp/kvz.log" >&2; exit 1
fi
SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
# Xcode 16.4's sanitizer runtime hangs at start on macOS 27: on a Mac the test is built without them
[ "$(uname)" = Darwin ] && SAN=
FFMPEG=$(command -v ffmpeg)
build() { # SOURCE OUT
	${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror $SAN -I"$tmp/kvz" -Itools/ios27/hevcenc tools/hevcenc_test.c "$1" \
		"$tmp/kvz/libkvazaar.a" -lpthread -lm -o "$2"
}
build tools/ios27/hevcenc/hevcenc_core.c "$tmp/hevcenc_test"
mkdir "$tmp/run"
"$tmp/hevcenc_test" "$FFMPEG" "$tmp/run" 2> "$tmp/stderr" || { cat "$tmp/stderr" >&2; exit 1; }

# the core broken on purpose: each must fail (a mutant that passes means the test does not see that fault)
mutant() { # NAME SED-ARGS...
	name=$1; shift
	sed "$@" tools/ios27/hevcenc/hevcenc_core.c > "$tmp/m.c"
	if cmp -s "$tmp/m.c" tools/ios27/hevcenc/hevcenc_core.c; then
		echo "hevcenc-test: the mutant '$name' changes nothing (the core moved?)" >&2; exit 1
	fi
	cp tools/ios27/hevcenc/hevcenc_core.h "$tmp/"
	build "$tmp/m.c" "$tmp/mutant"
	rm -rf "$tmp/run"; mkdir "$tmp/run"
	if timeout 60 "$tmp/mutant" "$FFMPEG" "$tmp/run" > "$tmp/m.out" 2>&1; then
		echo "hevcenc-test: the mutant '$name' passed the test" >&2; exit 1
	fi
	echo "hevcenc-test: mutant '$name' fails, as it must ($(grep -c '^FAIL' "$tmp/m.out") failed checks)"
}
mutant "U and V of NV12 swapped" -e 's/u\[x\] = im->plane\[1\]\[(size_t)sy \* im->stride\[1\] + 2 \* (size_t)sx\];/u[x] = im->plane[1][(size_t)sy * im->stride[1] + 2 * (size_t)sx + 1];/' \
	-e 's/v\[x\] = im->plane\[1\]\[(size_t)sy \* im->stride\[1\] + 2 \* (size_t)sx + 1\];/v[x] = im->plane[1][(size_t)sy * im->stride[1] + 2 * (size_t)sx];/'
mutant "the luma rows read at the width, not the stride" -e 's/(y < h ? y : h - 1) \* im->stride\[0\]/(y < h ? y : h - 1) * (size_t)w/'
mutant "the PPS dropped" -e 's/type == NAL_PPS ? &out->pps/type == 99 ? \&out->pps/'
mutant "the unit lengths little-endian" -e 's/(uint8_t)(nal_bytes >> 24)/(uint8_t)(LOW)/' -e 's/= (uint8_t)nal_bytes;/= (uint8_t)(nal_bytes >> 24);/' \
	-e 's/(uint8_t)(LOW)/(uint8_t)nal_bytes/'
mutant "the range never said full" -e 's/cfg->vui.fullrange = p->full_range ? 1 : 0;/cfg->vui.fullrange = 0;/'
mutant "the quality's scale upside down" -e 's/qp = quality >= 0.5 ? 50.0 - 40.0 \* quality : 51.0 - 42.0 \* quality;/qp = 10.0 + 41.0 * quality;/'
mutant "V of I420 read from the U plane" -e 's/v\[x\] = im->plane\[2\]\[(size_t)sy \* im->stride\[2\]/v[x] = im->plane[1][(size_t)sy * im->stride[1]/'
echo "hevcenc-test: passed"
