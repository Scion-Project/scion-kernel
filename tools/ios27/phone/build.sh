#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/phone/build.sh [OUT]: scion-phoned (calls and texts between the modem and iOS) and ph.dylib (its library in
# callservicesd, InCallService and imagent) for the iOS 27 root -> OUT (default: ./out). arm64 only, signed ad hoc. Needs Xcode's
# iPhoneOS SDK. docs/pixel10-cellular.md
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/out}
S=$HERE/../../../userland/src/phone
mkdir -p "$OUT"
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
cc() { xcrun --sdk iphoneos clang -arch arm64 -isysroot "$SDK" -miphoneos-version-min=15.0 -O2 -Wall -Wextra -Werror -Wno-unused-parameter "$@"; }
cc -framework CoreFoundation -o "$OUT/scion-phoned" "$S/ios/phoned.c" "$S/ios/phone_ask.c" "$S/phone_loop.c" "$S/phone_service.c" \
	"$S/phone_texts.c" "$S/phone_store.c" "$S/sms_pdu.c" "$S/sit_client.c" "$S/sit_calls.c" "$S/sit_start.c" "$S/sit_heard.c" "$S/sit_config.c"
cc -fobjc-arc -dynamiclib -install_name /usr/lib/ph.dylib -framework Foundation -o "$OUT/ph.dylib" "$S/ios/phone_lib.m" \
	"$S/ios/calls_provider.m" "$S/ios/calls_screen.m" "$S/ios/texts.m"
for b in scion-phoned ph.dylib; do
	codesign -f -s - "$OUT/$b" 2>/dev/null
	[ "$(lipo -archs "$OUT/$b")" = arm64 ] || { echo "build.sh: $b is not plain arm64" >&2; exit 1; }
done
(cd "$OUT" && shasum -a 256 scion-phoned ph.dylib)
