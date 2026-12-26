#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/hevcenc/build.sh [OUTDIR]: the software HEVC encoder for the iOS 27 root -> OUTDIR (default: here):
#   hevcenc27.dylib  the encoder library inserted into videocodecd (hevcenc27.c, hevcenc_core.c, kvazaar linked in)
#   heicprobe        the phone test's probe (heicprobe.c; docs/ios27/HEVC-ENCODE.md)
#   LICENSE.kvazaar  kvazaar's licence (BSD-3-Clause), which goes on the root with the library
# kvazaar is fetched at its pinned commit and built for the phone first (kvazaar.sh ios, into OUTDIR/kvazaar-ios). Signed ad
# hoc, as the other inserted libraries of this root; every warning of this code is an error. Needs Xcode's iPhoneOS SDK
# (DEVELOPER_DIR) and cmake.
#   SCION_ARCH       arm64 (default: the S9) or arm64e (the Pixel 10, whose videocodecd is Apple's own arm64e program)
#   SCION_PAGE_SIZE  of the signature: 16384 for the Pixel 10's kernel (default: codesign's own)
set -eu
ARCH=${SCION_ARCH:-arm64}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE}
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
sh "$HERE/kvazaar.sh" "$([ "$ARCH" = arm64e ] && echo ios-arm64e || echo ios)" "$OUT/kvazaar-ios" >&2
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
cc() { # MIN ARGS...: MIN the oldest iOS (the library: 16.0, as the root's others; the probe uses iOS 17.4's keys)
	min=$1; shift
	xcrun --sdk iphoneos clang -arch "$ARCH" -isysroot "$SDK" -miphoneos-version-min="$min" -O2 -Wall -Wextra -Werror "$@"
}
cc 16.0 -dynamiclib -install_name /usr/lib/hevcenc27.dylib -Wl,-no_warn_inits -I"$OUT/kvazaar-ios" -I"$HERE/../../../userland/src" \
	-framework CoreFoundation -framework CoreMedia -framework CoreVideo \
	-o "$OUT/hevcenc27.dylib" "$HERE/hevcenc27.c" "$HERE/hevcenc_core.c" "$OUT/kvazaar-ios/libkvazaar.a"
cc 17.4 -framework CoreFoundation -framework CoreGraphics -framework CoreMedia -framework CoreVideo -framework ImageIO \
	-framework VideoToolbox -o "$OUT/heicprobe" "$HERE/heicprobe.c"
for f in hevcenc27.dylib heicprobe; do
	codesign -f -s - ${SCION_PAGE_SIZE:+--pagesize "$SCION_PAGE_SIZE"} "$OUT/$f" 2>/dev/null
	[ "$(lipo -archs "$OUT/$f")" = "$ARCH" ] || { echo "build.sh: $f is not $ARCH alone" >&2; exit 1; }
done
cp "$OUT/kvazaar-ios/LICENSE.kvazaar" "$OUT/LICENSE.kvazaar"
(cd "$OUT" && shasum -a 256 hevcenc27.dylib heicprobe)
