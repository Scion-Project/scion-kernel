#!/bin/bash
# SPDX-License-Identifier: MIT-0
# build.sh OUT_DIR : userland/src/thermald.c for iOS 27 as OUT_DIR/bin/scion-thermald, ad-hoc signed, and its LaunchDaemon into
# OUT_DIR/daemons. SCION_ARCH (arm64), SCION_PAGE_SIZE (4096): the Pixel's root wants arm64e and 16384. Needs Xcode's iPhoneOS SDK.
set -euo pipefail
OUT=${1:?usage: build.sh OUT_DIR}
HERE=$(cd "$(dirname "$0")" && pwd)
ARCH=${SCION_ARCH:-arm64}
mkdir -p "$OUT/bin" "$OUT/daemons"
xcrun --sdk iphoneos clang -arch "$ARCH" -isysroot "$(xcrun --sdk iphoneos --show-sdk-path)" -miphoneos-version-min=16.0 -O2 -Wall -Wextra \
	-o "$OUT/bin/scion-thermald" "$HERE/../../../userland/src/thermald.c"
codesign --force --sign - --pagesize "${SCION_PAGE_SIZE:-4096}" --identifier org.scion.thermald "$OUT/bin/scion-thermald"
[[ $(lipo -archs "$OUT/bin/scion-thermald") == "$ARCH" ]] || { echo "build.sh: scion-thermald is not $ARCH" >&2; exit 1; }
cp "$HERE/org.scion.thermald.plist" "$OUT/daemons/"
