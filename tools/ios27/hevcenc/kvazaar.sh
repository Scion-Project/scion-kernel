#!/bin/sh
# SPDX-License-Identifier: MIT-0
# tools/ios27/hevcenc/kvazaar.sh TARGET OUTDIR : kvazaar, the HEVC encoder under the S9's software HEVC encoder
# (hevcenc_core.c), fetched at a pinned commit and built as a static library: OUTDIR/libkvazaar.a and OUTDIR/kvazaar.h.
#   TARGET  host (this machine: the host tests) or ios (arm64, the iPhoneOS SDK of DEVELOPER_DIR's Xcode: the phone)
#           or ios-arm64e (the same with pointer authentication: the Pixel 10)
# kvazaar is BSD-3-Clause (its LICENSE, since its 2021 relicensing; LICENSES.md). Nothing of it is in this repository: the
# archive is fetched from GitHub and must have the SHA-256 below (tools/fetch-archive.sh), into KVAZAAR_CACHE (default
# build/kvazaar/, not in git); its LICENSE comes out as OUTDIR/LICENSE.kvazaar. Only the library is built: no kvazaar program, no tests. Needs cmake and a C compiler.
# kvazaar has no NEON code: on arm64 it is plain C (it says "no SIMD optimizations" when an encoder opens).
set -eu
KVAZAAR_COMMIT=6040962bed5cc68c5ad01234c38c08b8b2822068  # v2.3.2
KVAZAAR_SHA256=12fd0f8f63627c8ce7c8e8398c0dddbaa9e3c7bec9d9af9260f45447c4d56fae
TARGET=${1:?usage: kvazaar.sh host|ios|ios-arm64e OUTDIR}
OUT=${2:?usage: kvazaar.sh host|ios|ios-arm64e OUTDIR}
SK=$(cd "$(dirname "$0")/../../.." && pwd)
CACHE=${KVAZAAR_CACHE:-$SK/build/kvazaar}
command -v cmake > /dev/null || { echo "kvazaar.sh: no cmake" >&2; exit 1; }
mkdir -p "$CACHE" "$OUT"
OUT=$(cd "$OUT" && pwd)
. "$SK/tools/fetch-archive.sh"
cd "$CACHE"
fetch_archive kvazaar-$KVAZAAR_COMMIT.tar.gz https://github.com/ultravideo/kvazaar/archive/$KVAZAAR_COMMIT.tar.gz $KVAZAAR_SHA256 ||
	{ echo "kvazaar.sh: no kvazaar archive with SHA-256 $KVAZAAR_SHA256" >&2; exit 1; }
SRC=$CACHE/kvazaar-$KVAZAAR_COMMIT
[ -f "$SRC/CMakeLists.txt" ] || { rm -rf "$SRC"; tar xzf kvazaar-$KVAZAAR_COMMIT.tar.gz; }
B=$CACHE/build-$TARGET
rm -rf "$B"
set -- -S "$SRC" -B "$B" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_KVAZAAR_BINARY=OFF \
	-DUSE_CRYPTO=OFF -DGIT_SUBMODULE=OFF
case $TARGET in
host)
	# on a Mac, Xcode's compiler and SDK (DEVELOPER_DIR), not whatever cc the Command Line Tools give
	[ "$(uname)" != Darwin ] || set -- "$@" -DCMAKE_C_COMPILER="$(xcrun --sdk macosx -f clang)" -DCMAKE_OSX_SYSROOT="$(xcrun --sdk macosx --show-sdk-path)"
	cmake "$@" > "$B.log" 2>&1 || { tail -20 "$B.log" >&2; exit 1; } ;;
ios|ios-arm64e)
	ARCH=arm64; [ "$TARGET" = ios ] || ARCH=arm64e
	# CMAKE_SYSTEM_PROCESSOR: kvazaar's CMakeLists decides its x86 files from it (unset, cmake 3.x stops on it)
	cmake "$@" -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_SYSTEM_PROCESSOR=arm64 -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
		-DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DCMAKE_OSX_SYSROOT="$(xcrun --sdk iphoneos --show-sdk-path)" \
		-DCMAKE_C_COMPILER="$(xcrun --sdk iphoneos -f clang)" > "$B.log" 2>&1 || { tail -20 "$B.log" >&2; exit 1; } ;;
*) echo "kvazaar.sh: what is target '$TARGET'? (host, ios or ios-arm64e)" >&2; exit 1 ;;
esac
cmake --build "$B" --target kvazaar -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)" >> "$B.log" 2>&1 || { tail -30 "$B.log" >&2; exit 1; }
lib=$(find "$B" -name libkvazaar.a | head -1)
[ -n "$lib" ] || { echo "kvazaar.sh: no libkvazaar.a in $B" >&2; exit 1; }
cp "$lib" "$OUT/libkvazaar.a"
cp "$SRC/src/kvazaar.h" "$OUT/kvazaar.h"
cp "$SRC/LICENSE" "$OUT/LICENSE.kvazaar"   # BSD-3-Clause: its notice goes with the binary (97-hevc-enc.sh)
echo "kvazaar.sh: kvazaar $KVAZAAR_COMMIT ($TARGET) -> $OUT/libkvazaar.a"
