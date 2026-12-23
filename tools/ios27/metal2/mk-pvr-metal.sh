#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's native Metal driver (pvr-metal under native-metal) for the phone: $W/stage/libpvr_metal.dylib, ad hoc
# signed (unstripped in $W/sym), linked with Mesa's NIR (mk-mesa-nir.sh, which this runs). SCION_ARCH=arm64e and
# SCION_PAGE_SIZE=16384 are what the Pixel's root asks for: its programs are Apple's own, and dyld loads only arm64e into
# them (default: arm64). The frontend opens it as it opens the Galaxy S9's libmali_metal.dylib, and only for a process
# /var/local/mtl2-native names. Nothing builds it by default: NATIVE_DRIVER=pvr tools/ios27/metal/mk-bundle27.sh puts it in
# a bundle.
#   DEVELOPER_DIR=<Xcode 16.4> [W=...] [SCION_ARCH=arm64e SCION_PAGE_SIZE=16384] tools/ios27/metal2/mk-pvr-metal.sh
#   SYNTAX_ONLY=1 ... : check every file and stop
set -e
W=${W:-$PWD/build/metal27}; SB=${SB:-$(cd "$(dirname "$0")/../../.." && pwd)}; cd "$SB"
: "${DEVELOPER_DIR:?set DEVELOPER_DIR to an Xcode}"; export DEVELOPER_DIR
ARCH=${SCION_ARCH:-arm64}
CC="xcrun --sdk iphoneos clang -arch $ARCH -mios-version-min=16.0"
MB=$W/build/mesa/nir-$ARCH
PM=$SB/pvr-metal
NM=$SB/native-metal
AIR=$SB/tools/mesa/air
O=$W/pvr-metal
W=$W SB=$SB SCION_ARCH=$ARCH tools/ios27/metal2/mk-mesa-nir.sh
rm -rf "$O" && mkdir -p "$O/gen" "$W/stage" "$W/sym"
. tools/ios27/metal2/native-lib.sh

python3 "$NM/tools/gen-stubs.py" tools/ios27/metal2/bridge/NativeMetalObjects.h "$O/gen" "$NM"/src/*/*.c
python3 tools/ios27/metal2/mesa-cflags.py "$MB" "$O/mesa.cflags" nir
MESA_CFLAGS=$(cat "$O/mesa.cflags")
FLAGS="-std=gnu11 -O2 -g -Wall -Wno-unused-function -Wno-sign-compare -I$O/gen -I$NM/include -I$NM/src -Itools/ios27/metal2/bridge -I$AIR"
for d in "$PM"/driver/*/ "$PM/stream/" "$PM/state/" "$PM/compiler/" "$PM"/compiler/*/ drivers/gpu/pvr/program/ drivers/gpu/pvr/mmu/ drivers/gpu/pvr/user/; do
	FLAGS="$FLAGS -I$d"
done
objs=""
# (compiler/sim, which runs shaders on a host, is only the tests')
for f in "$PM"/driver/*/*.c "$PM"/stream/*.c "$PM"/state/*.c "$PM"/compiler/isa/*.c "$PM"/compiler/ir/*.c "$PM"/compiler/back/*.c \
	"$PM"/compiler/nir/*.c "$PM"/compiler/graphics/*.c "$NM"/src/*/*.c; do
	# shellcheck disable=SC2086
	compile "$f" "$O/$(basename "$f" .c).o" $FLAGS -Werror $MESA_CFLAGS
done
native_front_end "$O/gen" "-I$PM/driver/include"
if [ -n "${SYNTAX_ONLY:-}" ]; then
	echo "mk-pvr-metal: every file compiles for iOS $ARCH (syntax only)"
	rm -rf "$O"
	exit 0
fi
# what is not there is said by the linker: no list of what may be missing, as nothing of Panfrost is used
libs=""
for l in compiler/nir/libnir.a compiler/libcompiler.a util/libmesa_util.a util/blake3/libblake3.a c11/impl/libmesa_util_c11.a; do
	[ ! -f "$MB/src/$l" ] || libs="$libs $MB/src/$l"
done
# shellcheck disable=SC2086
native_dylib libpvr_metal $objs $libs
rm -rf "$O"
