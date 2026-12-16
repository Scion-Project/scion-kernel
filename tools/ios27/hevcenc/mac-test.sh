#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/hevcenc/mac-test.sh : the encoder library through VideoToolbox, on a Mac (macOS 27's VideoToolbox has the
# class layout and registration iOS 27's has): kvazaar built for the Mac, hevcenc27.dylib built for the Mac, and
# hevcenc27test.c run against it (a session for 'hvc1' naming the encoder, CMPhoto's properties, pictures out, decoded by
# ffmpeg against a bar). Not in CI (Linux has no VideoToolbox): run it before a change to hevcenc27.c is pushed.
# usage: tools/ios27/hevcenc/mac-test.sh   (needs Xcode, cmake, ffmpeg)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
command -v ffmpeg > /dev/null || { echo "mac-test: no ffmpeg" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sh "$HERE/kvazaar.sh" host "$tmp/kvz" >&2
SDK=$(xcrun --sdk macosx --show-sdk-path)
cc() { xcrun --sdk macosx clang -isysroot "$SDK" -O2 -g -Wall -Wextra -Werror "$@"; }
cc -dynamiclib -Wl,-no_warn_inits -I"$tmp/kvz" -I"$HERE/../../../userland/src" -framework CoreFoundation -framework CoreMedia -framework CoreVideo \
	-o "$tmp/hevcenc27.dylib" "$HERE/hevcenc27.c" "$HERE/hevcenc_core.c" "$tmp/kvz/libkvazaar.a"
cc -framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework VideoToolbox -o "$tmp/hevcenc27test" "$HERE/hevcenc27test.c"
mkdir "$tmp/run"
"$tmp/hevcenc27test" "$tmp/hevcenc27.dylib" "$(command -v ffmpeg)" "$tmp/run"
