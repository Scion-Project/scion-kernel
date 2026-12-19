#!/bin/bash
# SPDX-License-Identifier: MIT-0
# build-overlay.sh INPUTS OUT : the root's userland of docs/ios27/INSTALL-S9.md section 4 in one command, laid out in OUT as
# the root has it (the overlay/ directory that prepare-root-inputs.sh takes). In order, each step the script that already
# makes it (each says what it needs), stopping at the first that fails:
#   1. Mesa 25.0.7 with Panfrost (tools/ios27/mesa-ios/mk-mesa-ios.sh), then sbca, libsbgl and libOSMesa
#      (tools/ios27/ca-gpu/build-sbca27.sh, with the QuartzCore table of the build: IOS27_BUILD or tools/ios27/builds/DEFAULT)
#        -> OUT/usr/lib/sbca.dylib and s.dylib (the same library: the kernel's built-in sweetinject names s.dylib),
#           OUT/usr/local/starbite/lib/libOSMesa.8.dylib, libsbgl.dylib
#   2. the Metal compositor: Rust (tools/ios27/metal/rust.sh), metal2vulkan's bridge (bridge.sh), the host tools of Mesa 26
#      (build-host.sh), PanVK (mk-panvk27.sh), the bundle (mk-bundle27.sh)      -> OUT/System/Library/Extensions/StarbiteMetal.bundle
#      METAL=0 leaves it out (then boot with tools/ios27/cmdline/starlte-rc-gl.txt: the OpenGL ES compositor)
#   3. sbmtlc.dylib, m.dylib (the wallpaper stand-in) and b.dylib (the brightness slider): tools/ios27/s9/build-small-libs.sh
#   4. the stock wallpaper's 24 layers of the iPhone 11 (Clownfish and iOS 17), HEIC in YOUR IPSW's OS image, rewritten as
#      PNG data under the same names (sips), from INPUTS/os.dmg mounted read only -> OUT/Library/Wallpaper/...
# What the test phones' overlay has besides is left out on purpose: the test programs m2vtest/mtl27test and their jobs, the
# cc_fips_test stand-in (the cache pipeline reseals corecrypto: docs/ios27/CORECRYPTO.md), and var/local's lists, which
# steps.d/80-metal-ca.sh writes itself.
# Needs: Xcode 16.4 (DEVELOPER_DIR), Homebrew's bison, flex, meson, ninja, cmake and llvm (23), python3; about 10 GB in
# build/ and some hours (Mesa twice, Rust, LLVM's SPIR-V tools). Steps 1 and 2 were run in this order on the project's Mac
# over several days; this script was written on 28 November 2026 from those runs and has run end to end only in parts
# (step 3 on 28 November: b.dylib byte for byte the test phones' own, m.dylib with the same symbols); all four steps from a
# fresh clone on 12 December 2026 (the Mac mini, macOS 27.0.1, about 20 minutes). The overlay holds your
# IPSW's wallpaper: it is yours, never to be shared.
set -euo pipefail
IN=${1:?usage: build-overlay.sh INPUTS_DIR OUT_DIR}; OUT=${2:?usage: build-overlay.sh INPUTS_DIR OUT_DIR}
ROOT=$(cd "$(dirname "$0")/../../.." && pwd); T27=$ROOT/tools/ios27
: "${DEVELOPER_DIR:?DEVELOPER_DIR: Xcode 16.4 (export DEVELOPER_DIR=/Applications/Xcode_16.4.app/Contents/Developer)}"
export DEVELOPER_DIR PATH=/opt/homebrew/bin:$PATH
IOS27_BUILD=${IOS27_BUILD:-${BASE:-}}; [ -z "$IOS27_BUILD" ] || export IOS27_BUILD
[ -f "$IN/os.dmg" ] || { echo "build-overlay: no $IN/os.dmg (tools/ios27/s9/fetch-apple-inputs.sh)" >&2; exit 1; }
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
step() { echo; echo "== build-overlay: $*"; }
STEPS=${STEPS:-1234}    # STEPS=34: only those steps (again), the others' output left as it is in OUT
want() { case "$STEPS" in *"$1"*) return 0 ;; esac; echo; echo "== build-overlay: step $1 skipped (STEPS=$STEPS)"; return 1; }
cd "$ROOT"

if want 1; then
step "1. Mesa 25.0.7 + Panfrost, sbca, libsbgl"
tools/ios27/mesa-ios/mk-mesa-ios.sh
MV=$ROOT/build/mesa-ios/mesa-25.0.7; OSM=$ROOT/build/mesa-ios/build-pan/src/gallium/targets/osmesa/libOSMesa.8.dylib
MESA=$MV OSMESA=$OSM tools/ios27/ca-gpu/build-sbca27.sh
CA=$ROOT/out   # build-sbca27.sh writes out/ at the top of the tree
mkdir -p "$OUT/usr/lib" "$OUT/usr/local/starbite/lib"
cp "$CA/libsbca.dylib" "$OUT/usr/lib/sbca.dylib"; cp "$CA/libsbca.dylib" "$OUT/usr/lib/s.dylib"
cp "$CA/libOSMesa.8.dylib" "$CA/libsbgl.dylib" "$OUT/usr/local/starbite/lib/"
fi

if ! want 2; then :
elif [ "${METAL:-1}" = 1 ]; then
	step "2. the Metal compositor (Rust, the bridge, Mesa 26's host tools, PanVK, the bundle)"
	export W=$ROOT/build/metal27
	sh tools/ios27/metal/rust.sh
	sh tools/ios27/metal/bridge.sh
	tools/ios27/metal/build-host.sh
	[ -x "$W/venv/bin/meson" ] || { python3 -m venv "$W/venv" && "$W/venv/bin/pip" -q install meson mako pyyaml packaging; }
	tools/ios27/metal/mk-panvk27.sh
	sh tools/ios27/metal/mk-bundle27.sh
	mkdir -p "$OUT/System/Library/Extensions"
	rm -rf "$OUT/System/Library/Extensions/StarbiteMetal.bundle"
	cp -R "$W/stage/StarbiteMetal.bundle" "$OUT/System/Library/Extensions/"
else
	step "2. METAL=0: no Metal compositor (boot with tools/ios27/cmdline/starlte-rc-gl.txt)"
fi

if want 3; then
step "3. sbmtlc.dylib, m.dylib, b.dylib"
tools/ios27/s9/build-small-libs.sh "$OUT"
fi

if want 4; then
step "4. the wallpaper's layers from your IPSW, as PNG data"
mnt=$(mktemp -d /tmp/osdmg.XXXXXX)
hdiutil attach -readonly -nobrowse -imagekey diskimage-class=CRawDiskImage -mountpoint "$mnt" "$IN/os.dmg" >/dev/null
n=0
while IFS= read -r f; do
	rel=${f#"$mnt"/}; mkdir -p "$OUT/$(dirname "$rel")"
	sips -s format png "$f" --out "$OUT/$rel.png" >/dev/null && mv "$OUT/$rel.png" "$OUT/$rel"; n=$((n + 1))
done < <(find "$mnt/Library/Wallpaper/Collections/Clownfish~iphone.wallpaperCollection" \
	"$mnt/Library/Wallpaper/Collections/iOS_17~iphone.wallpaperCollection" -path '*414w-896h*' -name '*.HEIC' 2>/dev/null | sort)
hdiutil detach "$mnt" >/dev/null || true; rmdir "$mnt" 2>/dev/null || true
echo "build-overlay: $n wallpaper layers (the test phones have 24)"
fi

step "done: $OUT"
(cd "$OUT" && find . -type f | sort | sed 's#^\./##')
echo "Next (INSTALL-S9.md section 5): prepare-root-inputs.sh <the cache> $OUT, then sudo build-root.sh inputs."
