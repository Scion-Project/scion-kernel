#!/bin/bash
# SPDX-License-Identifier: MIT-0
# build.sh OUT : soakd for iOS (arm64e as the Pixel's root wants it, SCION_ARCH=arm64 for the S9's), ad-hoc signed. Needs Xcode's iPhoneOS SDK.
set -euo pipefail
OUT=${1:?usage: build.sh OUT}; HERE=$(cd "$(dirname "$0")" && pwd)
xcrun --sdk iphoneos clang -arch "${SCION_ARCH:-arm64e}" -isysroot "$(xcrun --sdk iphoneos --show-sdk-path)" -miphoneos-version-min=16.0 \
	-O2 -Wall -Wextra -Werror -framework CoreFoundation -framework IOKit -o "$OUT" "$HERE/soakd.c" "$HERE/regions.c" "$HERE/openfiles.c"
codesign -f -s - --pagesize "${SCION_PAGE_SIZE:-16384}" "$OUT"
