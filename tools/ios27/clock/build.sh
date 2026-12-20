#!/bin/bash
# SPDX-License-Identifier: MIT-0
# build.sh OUT_DIR [--arch arm64|arm64e] [--pagesize 4096|16384] : scion-clockd (the calendar's floor, scion-clockd.c) for
# iOS, ad-hoc signed with the entitlement the kernel's settimeofday() asks for, into OUT_DIR/bin, and its LaunchDaemon into
# OUT_DIR/daemons. Needs Xcode with the iPhoneOS SDK. The time of the build is compiled in: the floor on a root that has no
# stamp of its own (steps.d/42-clock.sh writes one).
set -euo pipefail
OUT=${1:?usage: build.sh OUT_DIR [--arch arm64|arm64e] [--pagesize 4096|16384]}; shift
HERE=$(cd "$(dirname "$0")" && pwd)
ARCH=${SCION_ARCH:-arm64}; PAGESIZE=${SCION_PAGE_SIZE:-4096}
while [[ $# -gt 0 ]]; do
	case "$1" in
	--arch) ARCH=$2; shift 2 ;;
	--pagesize) PAGESIZE=$2; shift 2 ;;
	*) echo "build.sh: unknown option $1" >&2; exit 2 ;;
	esac
done
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
mkdir -p "$OUT/bin" "$OUT/daemons"
xcrun --sdk iphoneos clang -arch "$ARCH" -isysroot "$SDK" -miphoneos-version-min=16.0 -O2 -Wall -Wextra -Werror \
	-DCLOCK_FLOOR_COMPILED="$(date +%s)" -o "$OUT/bin/scion-clockd" "$HERE/scion-clockd.c"
codesign --force --sign - --pagesize "$PAGESIZE" --identifier org.scion.clockd \
	--entitlements "$HERE/scion-clockd.entitlements" "$OUT/bin/scion-clockd"
codesign --verify --strict "$OUT/bin/scion-clockd"
[[ $(lipo -archs "$OUT/bin/scion-clockd") == "$ARCH" ]] || { echo "build.sh: scion-clockd arch mismatch" >&2; exit 1; }
cp "$HERE/org.scion.clockd.plist" "$OUT/daemons/org.scion.clockd.plist"
echo "clock: built scion-clockd ($ARCH, pagesize=$PAGESIZE) in $OUT/bin"
