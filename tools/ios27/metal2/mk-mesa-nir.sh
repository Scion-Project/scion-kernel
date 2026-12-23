#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Mesa's NIR for the phone, and nothing else of Mesa: what a native Metal driver that brings its own compiler links
# (mk-pvr-metal.sh, the Pixel 10's). $W/build/mesa/nir-$SCION_ARCH, from the release and the sha256 that mk-panvk27.sh pins;
# none of its patches, which are all for PanVK. Kept: a second run only lets ninja look.
#   DEVELOPER_DIR=<Xcode> [W=...] [SCION_ARCH=arm64e] [MESA_TARBALL=...] tools/ios27/metal2/mk-mesa-nir.sh
# Needs meson, ninja, bison and python with mako and pyyaml: $W/venv and Homebrew's, as mk-panvk27.sh.
set -e
W=${W:-$PWD/build/metal27}; SB=${SB:-$(cd "$(dirname "$0")/../../.." && pwd)}
: "${DEVELOPER_DIR:?set DEVELOPER_DIR to an Xcode}"; export DEVELOPER_DIR
ARCH=${SCION_ARCH:-arm64}
MESA=$W/build/mesa
M=$MESA/nir-src/mesa-26.2.6
B=$MESA/nir-$ARCH
pin=$(sed -n 's/^MESA_SHA256=\([0-9a-f]*\)$/\1/p' "$SB/tools/ios27/metal/mk-panvk27.sh")
[ -n "$pin" ] || { echo "mk-mesa-nir: no MESA_SHA256 in mk-panvk27.sh"; exit 1; }
export PATH="$W/venv/bin:/opt/homebrew/opt/bison/bin:/opt/homebrew/bin:$PATH"

if [ "$(cat "$M/.scion-pin" 2>/dev/null)" != "$pin" ]; then
	rm -rf "$MESA/nir-src" "$MESA"/nir-arm64*
	mkdir -p "$MESA/nir-src"
	tarball=${MESA_TARBALL:-$MESA/mesa-26.2.6.tar.xz}
	[ -f "$tarball" ] || curl -sL --fail -o "$tarball" https://archive.mesa3d.org/mesa-26.2.6.tar.xz
	echo "$pin  $tarball" | shasum -a 256 -c - >/dev/null || { echo "$tarball: not Mesa 26.2.6's tarball (sha256)"; exit 1; }
	tar xJf "$tarball" -C "$MESA/nir-src"
	echo "$pin" > "$M/.scion-pin"
fi

if [ ! -f "$B/build.ninja" ]; then
	sdk=$(xcrun --sdk iphoneos --show-sdk-path)
	tools=$(dirname "$(xcrun --sdk iphoneos -f clang)")
	flags="'-arch', '$ARCH', '-isysroot', '$sdk', '-miphoneos-version-min=16.0'"
	cat > "$MESA/nir-$ARCH.ini" <<INI
[binaries]
c = ['$tools/clang', $flags]
cpp = ['$tools/clang++', $flags]
objc = ['$tools/clang', $flags]
ar = '$tools/ar'
ranlib = '$tools/ranlib'
strip = '$tools/strip'
pkg-config = 'false'

[host_machine]
system = 'darwin'
subsystem = 'ios'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'

[properties]
needs_exe_wrapper = true
INI
	# softpipe and OpenGL are named and never built: without a driver Mesa makes NIR an empty library (meson.build's
	# with_gfx_compute), and softpipe is the one that needs nothing else (mali-metal/tools/mesa-host.sh does the same)
	rm -rf "$B"
	meson setup "$B" "$M" --cross-file "$MESA/nir-$ARCH.ini" --wrap-mode=nofallback --buildtype=release -Db_ndebug=true -Dplatforms= \
		-Dgallium-drivers=softpipe -Dvulkan-drivers= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=true -Dgles1=disabled \
		-Dgles2=disabled -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
		-Dglvnd=disabled -Dvideo-codecs= -Dtools= -Dbuild-tests=false -Dllvm=disabled -Dshader-cache=disabled \
		-Dlmsensors=disabled > "$MESA/nir-$ARCH-meson.log" 2>&1 || { tail -30 "$MESA/nir-$ARCH-meson.log"; rm -rf "$B"; exit 1; }
fi
nice -n 10 ninja -j "${JOBS:-8}" -C "$B" src/compiler/nir/libnir.a src/compiler/libcompiler.a src/util/libmesa_util.a \
	src/util/blake3/libblake3.a src/c11/impl/libmesa_util_c11.a > "$MESA/nir-$ARCH-ninja.log" 2>&1 ||
	{ grep -B2 -A12 FAILED "$MESA/nir-$ARCH-ninja.log" | head -60; exit 1; }
echo "mk-mesa-nir: Mesa 26.2.6's NIR for $ARCH at $B"
