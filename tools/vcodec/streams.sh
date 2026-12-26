#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Makes tools/vcodec/streams.h: the first bytes of one-picture streams of ffmpeg's own test pattern, 642x362, for
# tools/vcodec_stream_test.c. Needs an ffmpeg with libx264, libx265, libaom, libsvtav1 and libvpx; the test itself does
# not run it. Other versions of the encoders write other bytes: the fields the test asks for are the same.
# usage: tools/vcodec/streams.sh > tools/vcodec/streams.h
set -e
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
make() { # name, bytes to skip (an IVF file's two headers), bytes to keep, ffmpeg's arguments
	name=$1 skip=$2 keep=$3
	shift 3
	ffmpeg -v error -y -f lavfi -i testsrc2=size=642x362:rate=25 -frames:v 1 "$@" "$tmp/s" 2>/dev/null >&2
	printf '/* %s */\nstatic const uint8_t %s[] = {\n' "$*" "$name"
	od -An -v -tx1 -w16 -j "$skip" -N "$keep" "$tmp/s" | sed 's/ \([0-9a-f][0-9a-f]\)/0x\1, /g; s/ $//; s/^/	/'
	printf '};\n'
}
echo '// SPDX-License-Identifier: MIT-0'
echo '/* tools/vcodec/streams.h: made by tools/vcodec/streams.sh; the starts of real streams of a test pattern, 642x362 */'
make h264_8 0 42 -pix_fmt yuv420p -c:v libx264 -level 4.1 -f h264
make h264_10 0 42 -pix_fmt yuv420p10le -c:v libx264 -f h264
make hevc_8 0 86 -pix_fmt yuv420p -c:v libx265 -x265-params log-level=none -f hevc
make hevc_10 0 86 -pix_fmt yuv420p10le -c:v libx265 -x265-params log-level=none -f hevc
make av1_8 0 32 -pix_fmt yuv420p -c:v libaom-av1 -cpu-used 8 -f obu
make av1_10 0 32 -pix_fmt yuv420p10le -c:v libsvtav1 -preset 12 -f obu
make av1_444 0 32 -pix_fmt yuv444p -c:v libaom-av1 -cpu-used 8 -f obu
make av1_rgb 0 32 -pix_fmt gbrp -c:v libaom-av1 -cpu-used 8 -f obu
make av1_grey 0 32 -pix_fmt gray -c:v libaom-av1 -cpu-used 8 -f obu
make vp9_8 44 24 -pix_fmt yuv420p -c:v libvpx-vp9 -cpu-used 8 -deadline realtime -f ivf
make vp9_10 44 24 -pix_fmt yuv420p10le -c:v libvpx-vp9 -cpu-used 8 -deadline realtime -f ivf
make vp9_422 44 24 -pix_fmt yuv422p -c:v libvpx-vp9 -cpu-used 8 -deadline realtime -f ivf
make vp9_rgb 44 24 -pix_fmt gbrp -c:v libvpx-vp9 -cpu-used 8 -deadline realtime -f ivf
