#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/video/build.sh [OUTDIR]: the S9's hardware video decoder for the iOS 27 root -> OUTDIR (default: here):
#   mfc27.dylib  the decoder library inserted into videocodecd (mfc27.c)
#   mfc27test    the phone test's tool (mfc27test.m, mfc27test_mp4.m; docs/ios27/VIDEO.md)
#   avfprobe     AVFoundation's view of a film: asset, reader, a muted player, a file server for a browser (avfprobe.m)
# arm64 only, signed ad hoc, as the other inserted libraries of this root; every warning is an error. Needs Xcode's
# iPhoneOS SDK (DEVELOPER_DIR).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
MFC=$HERE/../../../drivers/media/mfc
OUT=${1:-$HERE}
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
cc() {
	xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min=16.0 -O2 -Wall -Wextra -Werror -I"$MFC" "$@"
}
cc -dynamiclib -install_name /usr/lib/mfc27.dylib -Wl,-no_warn_inits -framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework IOSurface \
	-o "$OUT/mfc27.dylib" "$HERE/mfc27.c"
cc -fobjc-arc -lz -framework Foundation -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework IOSurface -framework QuartzCore \
	-framework VideoToolbox -o "$OUT/mfc27test" "$HERE/mfc27test.m" "$HERE/mfc27test_mp4.m"
cc -fobjc-arc -lz -framework Foundation -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework QuartzCore \
	-o "$OUT/avfprobe" "$HERE/avfprobe.m"
for f in mfc27.dylib mfc27test avfprobe; do
	codesign -f -s - "$OUT/$f" 2>/dev/null
	[ "$(lipo -archs "$OUT/$f")" = arm64 ] || { echo "build.sh: $f is not plain arm64" >&2; exit 1; }
done
(cd "$OUT" && shasum -a 256 mfc27.dylib mfc27test avfprobe)
