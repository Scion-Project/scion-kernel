#!/bin/bash
# SPDX-License-Identifier: MIT-0
# tools/ios27/looksmgr/build.sh OUT: looksmgr.app, built with the builder's Xcode (DEVELOPER_DIR) and ad-hoc signed for pages of
# SCION_PAGE_SIZE (default 4096, the S9's). The root step fullroot/steps.d/98-looksmgr.sh runs it.
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); O=${1:?usage: build.sh OUT}; A=$O/looksmgr.app
rm -rf "$A"; mkdir -p "$A"
cp "$H/Info.plist" "$H"/Icon@*.png "$A/"
xcrun --sdk iphoneos clang -arch arm64 -miphoneos-version-min=16.0 -O2 -Wall -Werror -fobjc-arc -framework UIKit -framework Foundation -framework CoreGraphics -o "$A/looksmgr" "$H/main.m"
codesign -f -s - --pagesize "${SCION_PAGE_SIZE:-4096}" --entitlements "$H/ent.plist" "$A"
