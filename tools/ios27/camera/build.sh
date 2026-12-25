#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/camera/build.sh [OUT]: the S9's camera for the iOS 27 root -> OUT (default ./cam.dylib): camera27.c (the
# library inserted into cameracaptured) with iOS 16.5's capture device, userland/src/camera_device.c and camera_isp.c, built
# for iOS 27: its formats N104's (the iPhone 11's, HAKIOS_CAMERA_N104), its lines to the console (HAKIOS_CAMERA_CONSOLE),
# its colour tunings, where there are any, from /private/var/hakios/camera (HAKIOS_CAMERA_FW). arm64 only, signed ad hoc,
# as the other inserted libraries of this root; SCION_ARCH=arm64e SCION_PAGE_SIZE=16384 for the Pixel 10's (its cameracaptured is
# arm64e and stays so). Needs Xcode's iPhoneOS SDK (DEVELOPER_DIR).
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../../../userland/src
OUT=${1:-$HERE/cam.dylib}
ARCH=${SCION_ARCH:-arm64}
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
xcrun --sdk iphoneos clang -arch "$ARCH" -isysroot "$SDK" -miphoneos-version-min=16.0 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations \
	-dynamiclib -install_name /usr/lib/cam.dylib \
	-DHAKIOS_CAMERA_N104 -DHAKIOS_CAMERA_CONSOLE '-DHAKIOS_CAMERA_FW="/private/var/hakios/camera"' -I"$SRC" -I"$HERE" -I"$HERE/../../../drivers/media/mfc" \
	-framework CoreFoundation -framework CoreMedia -framework CoreVideo -framework IOSurface -lobjc \
	-o "$OUT" "$HERE/camera27.c" "$HERE/camera_trace.c" "$HERE/camera_oslog.c" "$HERE/camera_formats.c" "$HERE/camera_apptrace.c" "$HERE/camera_statetrace.c" "$HERE/camera_layout.c" "$HERE/camera_refuse.c" "$HERE/camera_flowtrace.c" "$HERE/camera_colour.c" "$HERE/camera_sbtrace.c" "$HERE/camera_tenbit.c" "$HERE/camera_outputs.c" "$HERE/camera_flownext.c" "$HERE/camera_previewtrace.c" "$HERE/camera_stills.c" "$HERE/camera_encode.c" "$HERE/camera_film.c" "$HERE/camera_connecttrace.c" "$HERE/camera_metal.c" "$HERE/camera_pixeltrace.c" "$HERE/camera_stitchtrace.c" \
	"$SRC/camera_device.c" "$SRC/camera_tuning.c" "$SRC/camera_sensor.c" "$SRC/camera_factory.c" "$SRC/camera_say.c" "$SRC/camera_isp.c" "$SRC/camera_loops.c" "$SRC/camera_fast.c" "$SRC/camera_clean.c"
codesign -f -s - ${SCION_PAGE_SIZE:+--pagesize "$SCION_PAGE_SIZE"} "$OUT" 2>/dev/null
[ "$(lipo -archs "$OUT")" = "$ARCH" ] || { echo "build.sh: $(basename "$OUT") is not plain $ARCH" >&2; exit 1; }
shasum -a 256 "$OUT"
