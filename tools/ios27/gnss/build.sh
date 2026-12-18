#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/gnss/build.sh OUTDIR : the GNSS tools for the iOS 27 root, built with Xcode's iPhoneOS SDK (DEVELOPER_DIR):
#   OUTDIR/gnssrun   the receiver's bring-up and watch tool (gnssrun.c with userland/src/gnss_chip.c)
# arm64, signed ad hoc, as the other programs this root adds.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
SK=$(cd "$HERE/../../.." && pwd)
OUT=${1:?usage: build.sh OUTDIR}
mkdir -p "$OUT"
CC="xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -std=c11 -D_DEFAULT_SOURCE -Os -Wall -Wextra"
$CC -I"$HERE" -I"$SK/userland/src" "$HERE/gnssrun.c" "$SK/userland/src/gnss_chip.c" -o "$OUT/gnssrun"
codesign -f -s - "$OUT/gnssrun"
shasum -a 256 "$OUT/gnssrun"
