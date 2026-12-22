#!/bin/bash
# SPDX-License-Identifier: MIT-0
# Build the HakiOS App Store / Mescal / FairPlay / Activation compatibility dylibs for iOS 27.
# Usage: build.sh OUT_DIR [--arch arm64|arm64e] [--pagesize 4096|16384]
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
SRC="$HERE/src"
OUT=${1:?usage: build.sh OUT_DIR [--arch arm64|arm64e] [--pagesize 4096|16384]}
shift || true

ARCH=${SCION_ARCH:-arm64}
PAGESIZE=${SCION_PAGE_SIZE:-4096}
while [[ $# -gt 0 ]]; do
	case "$1" in
	--arch) ARCH=$2; shift 2 ;;
	--pagesize) PAGESIZE=$2; shift 2 ;;
	*) echo "build.sh: unknown option $1" >&2; exit 2 ;;
	esac
done

SDK=$(xcrun --sdk iphoneos --show-sdk-path)
CC=(xcrun --sdk iphoneos clang -arch "$ARCH" -isysroot "$SDK" -miphoneos-version-min=16.0 -O1 -Wl,-not_for_dyld_shared_cache -Wl,-no_warn_inits)

mkdir -p "$OUT/lib" "$OUT/bin"

xcrun --sdk iphoneos clang -arch "$ARCH" -isysroot "$SDK" -miphoneos-version-min=16.0 -O2 \
	-Wall -Wextra -Werror \
	-o "$OUT/bin/scion-fairplayd" "$SRC/scion_fairplayd.c"
codesign --force --sign - --pagesize "$PAGESIZE" --identifier "org.scion.fairplayd" "$OUT/bin/scion-fairplayd"
codesign --verify --strict "$OUT/bin/scion-fairplayd"
[[ $(lipo -archs "$OUT/bin/scion-fairplayd") == "$ARCH" ]] || { echo "build.sh: scion-fairplayd arch mismatch" >&2; exit 1; }

"${CC[@]}" -fobjc-arc -dynamiclib -install_name /usr/lib/libscion_mescal.dylib \
	-framework Foundation -lobjc \
	-o "$OUT/lib/libscion_mescal.dylib" "$SRC/inject_mescal.m"

"${CC[@]}" -fblocks -dynamiclib -install_name /usr/lib/libscion_store.dylib \
	-framework CoreFoundation -framework Foundation -lobjc -lc++abi \
	-o "$OUT/lib/libscion_store.dylib" "$SRC/inject_store.c"

# Our pages in the App Store app, from source lists (ios-hyper's storepages.m; loaded by libscion_store.dylib when
# HAKIOS_STORE_PAGES=1). Its three warnings are ios-hyper's code as it is.
"${CC[@]}" -fobjc-arc -dynamiclib -install_name /usr/lib/libscion_storepages.dylib \
	-Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-unneeded-internal-declaration \
	-Wno-deprecated-declarations -Wno-unknown-warning-option -Wno-implicit-enum-enum-cast -Wno-atomic-property-with-user-defined-accessor -Werror \
	-framework Foundation -framework UIKit -framework CoreGraphics -framework QuartzCore \
	-o "$OUT/lib/libscion_storepages.dylib" "$SRC/inject_storepages.m"

"${CC[@]}" -fblocks -dynamiclib -install_name /usr/lib/libscion_mad.dylib \
	-framework CoreFoundation -lobjc -Wl,-undefined,dynamic_lookup \
	-o "$OUT/lib/libscion_mad.dylib" "$SRC/inject_mad.c"

"${CC[@]}" -fblocks -dynamiclib -install_name /usr/lib/libscion_fairplay.dylib \
	-framework CoreFoundation -framework IOKit -lobjc -Wl,-undefined,dynamic_lookup \
	-o "$OUT/lib/libscion_fairplay.dylib" "$SRC/inject_fairplay.c"

"${CC[@]}" -O2 -fblocks -dynamiclib -install_name /usr/lib/libscion_kc.dylib \
	-framework CoreFoundation -framework Security -lobjc \
	-o "$OUT/lib/libscion_kc.dylib" "$SRC/inject_kc.c"

for f in libscion_mescal.dylib libscion_store.dylib libscion_mad.dylib libscion_fairplay.dylib libscion_kc.dylib libscion_storepages.dylib; do
	codesign --force --sign - --pagesize "$PAGESIZE" --identifier "org.scion.${f%.dylib}" "$OUT/lib/$f"
	codesign --verify --strict "$OUT/lib/$f"
	got=$(lipo -archs "$OUT/lib/$f")
	[[ $got == "$ARCH" ]] || { echo "build.sh: $f arch mismatch: got $got want $ARCH" >&2; exit 1; }
done

echo "appstore: built 6 dylibs ($ARCH, pagesize=$PAGESIZE) in $OUT/lib"
