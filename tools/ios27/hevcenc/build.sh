#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/hevcenc/build.sh [OUTDIR]: the S9's software HEVC encoder for the iOS 27 root -> OUTDIR (default: here):
#   hevcenc27.dylib  the encoder library inserted into videocodecd (hevcenc27.c, hevcenc_core.c, kvazaar linked in)
#   heicprobe        the phone test's probe (heicprobe.c; docs/ios27/HEVC-ENCODE.md)
#   LICENSE.kvazaar  kvazaar's licence (BSD-3-Clause), which goes on the root with the library
# kvazaar is fetched at its pinned commit and built for the phone first (kvazaar.sh ios, into OUTDIR/kvazaar-ios). arm64
# only, signed ad hoc, as the other inserted libraries of this root; every warning of this code is an error. Needs Xcode's
# iPhoneOS SDK (DEVELOPER_DIR) and cmake.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
sh "$HERE/kvazaar.sh" ios "$OUT/kvazaar-ios" >&2
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
cc() { # MIN ARGS...: MIN the oldest iOS (the library: 16.0, as the root's others; the probe uses iOS 17.4's keys)
	min=$1; shift
	xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$min" -O2 -Wall -Wextra -Werror "$@"
}
cc 16.0 -dynamiclib -install_name /usr/lib/hevcenc27.dylib -Wl,-no_warn_inits -I"$OUT/kvazaar-ios" -I"$HERE/../../../userland/src" \
	-framework CoreFoundation -framework CoreMedia -framework CoreVideo \
	-o "$OUT/hevcenc27.dylib" "$HERE/hevcenc27.c" "$HERE/hevcenc_core.c" "$OUT/kvazaar-ios/libkvazaar.a"
cc 17.4 -framework CoreFoundation -framework CoreGraphics -framework CoreMedia -framework CoreVideo -framework ImageIO \
	-framework VideoToolbox -o "$OUT/heicprobe" "$HERE/heicprobe.c"
for f in hevcenc27.dylib heicprobe; do
	codesign -f -s - "$OUT/$f" 2>/dev/null
	[ "$(lipo -archs "$OUT/$f")" = arm64 ] || { echo "build.sh: $f is not plain arm64" >&2; exit 1; }
done
cp "$OUT/kvazaar-ios/LICENSE.kvazaar" "$OUT/LICENSE.kvazaar"
(cd "$OUT" && shasum -a 256 hevcenc27.dylib heicprobe)
