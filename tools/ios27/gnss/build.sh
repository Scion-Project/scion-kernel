#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/gnss/build.sh OUTDIR : the GNSS tools for the iOS 27 root, built with Xcode's iPhoneOS SDK (DEVELOPER_DIR):
#   OUTDIR/gnssrun       the receiver's bring-up and watch tool
#   OUTDIR/scion-gnssd   the receiver as locationd's com.apple.gpsd service
#   OUTDIR/cl-probe      a CoreLocation client that reports what reaches apps (counts and accuracy, no position)
# arm64, signed ad hoc, as the other programs this root adds.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SK=$(cd "$HERE/../../.." && pwd)
OUT=${1:?usage: build.sh OUTDIR}
mkdir -p "$OUT"
CC="xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -std=c11 -D_DEFAULT_SOURCE -Os -Wall -Wextra"
INC="-I$HERE -I$SK/userland/src"
$CC $INC "$HERE/gnssrun.c" "$HERE/gnss_bringup.c" "$SK/userland/src/gnss_chip.c" -o "$OUT/gnssrun"
$CC $INC -fblocks "$HERE/scion-gnssd.c" "$HERE/gpsd_wire.c" "$HERE/nmea_fix.c" \
	"$HERE/receiver_loop.c" "$HERE/receiver_made_up.c" "$HERE/nmea_receiver.c" \
	"$HERE/receiver_s9.c" "$HERE/gnss_bringup.c" "$SK/userland/src/gnss_chip.c" \
	"$HERE/receiver_kepler.c" "$HERE/kepler/session.c" "$HERE/kepler/chpp.c" "$HERE/kepler/betp.c" "$HERE/kepler/osp.c" \
	-framework CoreFoundation -o "$OUT/scion-gnssd"
xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -Os -Wall -Wextra -fobjc-arc "$HERE/cl-probe.m" \
	-framework Foundation -framework CoreLocation -o "$OUT/cl-probe"
codesign -f -s - "$OUT/gnssrun"
codesign -f -s - --entitlements "$HERE/cl-probe.entitlements" "$OUT/cl-probe"
codesign -f -s - --entitlements "$HERE/scion-gnssd.entitlements" "$OUT/scion-gnssd"
shasum -a 256 "$OUT/gnssrun" "$OUT/scion-gnssd" "$OUT/cl-probe"
