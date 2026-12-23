#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/camera/build-test.sh [OUT_DIR]: the S9's iOS 27 camera library (cam.dylib, build.sh) builds from this
# checkout, as plain arm64, with no warning from the shared camera sources (userland/src/camera_*.c), cam_upstream's code
# included; and camera_test (userland/src/camera_test.c with camera_isp.c: the kernel's frames and the ISP with no
# capture graph and no Camera app) builds for iOS 27 too. With OUT_DIR both are kept there for a phone run.
# Needs Xcode's iPhoneOS SDK: on a host without one (the VPS runner) it says so and passes, as check.yml's Mesa steps do.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../../../userland/src
if ! command -v xcrun >/dev/null 2>&1 || ! xcrun --sdk iphoneos --show-sdk-path >/dev/null 2>&1; then
	echo "camera build-test: skip: no iPhoneOS SDK on this host (xcrun --sdk iphoneos)"
	exit 0
fi
T=$(mktemp -d "${TMPDIR:-/tmp}/cam-build.XXXXXX")
trap 'rm -rf "$T"' EXIT INT TERM
if ! sh "$HERE/build.sh" "$T/cam.dylib" > "$T/build.log" 2>&1; then
	cat "$T/build.log"
	echo "camera build-test: FAILED: build.sh did not build cam.dylib" >&2
	exit 1
fi
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
if ! xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min=16.0 -O2 -Wall -Wextra \
	-Wno-unused-parameter -I"$SRC" -o "$T/camera_test" "$SRC/camera_test.c" "$SRC/camera_isp.c" "$SRC/camera_loops.c" >> "$T/build.log" 2>&1; then
	cat "$T/build.log"
	echo "camera build-test: FAILED: camera_test did not build for iOS 27" >&2
	exit 1
fi
codesign -f -s - "$T/camera_test" 2>/dev/null || true
if grep -E 'userland/src/camera_[a-z_]+\.c:[0-9]+:[0-9]+: (warning|error)' "$T/build.log"; then
	echo "camera build-test: FAILED: warnings from the shared camera sources (above)" >&2
	exit 1
fi
if [ $# -ge 1 ]; then
	mkdir -p "$1"
	cp "$T/cam.dylib" "$T/camera_test" "$1/"
fi
echo "camera build-test: cam.dylib built ($(wc -c < "$T/cam.dylib" | tr -d ' ') bytes, $(lipo -archs "$T/cam.dylib")), camera_test built ($(lipo -archs "$T/camera_test"))"
