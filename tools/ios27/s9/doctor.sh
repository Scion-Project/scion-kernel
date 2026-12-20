#!/bin/bash
# SPDX-License-Identifier: MIT-0
# doctor.sh [IPSW] [INPUTS_DIR] : before an evening is spent on it, say what this Mac still lacks for an iOS 27 build for the
# Galaxy S9 (docs/ios27/BUILD-27.3.md, docs/ios27/INSTALL-S9.md), and how to get each thing. It reads only: nothing is
# built, fetched, mounted or written, and no phone is asked anything.
#
#   tools/ios27/s9/doctor.sh                                         the tools, Xcode, the Kernel Debug Kit, the disk, the firmware
#   IOS27_BUILD=24C69 tools/ios27/s9/doctor.sh ~/Downloads/iPhone12,1_27.3_24C69_Restore.ipsw
#                                                                    ... and that restore image against tools/ios27/builds/24C69.conf
#   IOS27_BUILD=24C69 tools/ios27/s9/doctor.sh IPSW inputs           ... and what fetch-apple-inputs.sh already made in inputs/
#
# The build is IOS27_BUILD, else tools/ios27/builds/DEFAULT. DOCTOR_HASH=1 also checks the restore image's SHA-256 (it reads
# all 10 GB: a minute or two). Each line is one of
#   ok     in place
#   WARN   the build goes on without it, and a named part of the result is then missing or slower
#   FAIL   a step of the build stops without it
# Exit status: 0 no FAIL, 1 at least one FAIL, 2 usage. bash 3.2 (macOS's /bin/bash).
set -u
case ${1:-} in -h|--help) sed -n 3,17p "$0" | sed 's/^# \{0,1\}//'; exit 0 ;; esac
[ $# -le 2 ] || { echo "usage: doctor.sh [IPSW] [INPUTS_DIR]" >&2; exit 2; }
IPSW=${1:-}; INPUTS=${2:-}
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../../.." && pwd)
. "$HERE/../builds/build-conf.sh"

fails=0; warns=0
ok()   { printf 'ok    %s\n' "$*"; }
warn() { printf 'WARN  %s\n' "$1"; shift; for l in "$@"; do printf '      %s\n' "$l"; done; warns=$((warns + 1)); }
fail() { printf 'FAIL  %s\n' "$1"; shift; for l in "$@"; do printf '      %s\n' "$l"; done; fails=$((fails + 1)); }
head_() { printf '\n== %s\n' "$*"; }
have() { command -v "$1" >/dev/null 2>&1; }

# ---------------------------------------------------------------------------------------------------------------- the build
head_ "The iOS build"
BUILD=${IOS27_BUILD:-${BASE:-$(ios27_build_default)}}
if [ ! -f "$HERE/../builds/$BUILD.conf" ]; then
	fail "no tools/ios27/builds/$BUILD.conf" "builds that have one: $(ios27_build_list). IOS27_BUILD=<build> picks one."
	BUILD=
else
	VERSION=$(ios27_build_get "$BUILD" VERSION); STATUS=$(ios27_build_get "$BUILD" STATUS)
	ok "build $BUILD (iOS $VERSION, $(ios27_build_get "$BUILD" PRODUCT)); status in its .conf: $STATUS; default build: $(ios27_build_default)"
	if [ "${IOS27_BUILD:-${BASE:-}}" != "$BUILD" ] || [ -z "${IOS27_BUILD:-${BASE:-}}" ]; then
		ok "IOS27_BUILD is not set: every tool uses the default, $BUILD"
	else
		ok "IOS27_BUILD=$BUILD: set it for every step, and under sudo on sudo's own line (sudo IOS27_BUILD=$BUILD ...)"
	fi
	p=$(ios27_build_get "$BUILD" PATCHES)
	if [ -n "$p" ] && [ -f "$HERE/../$p" ]; then ok "cache patch list tools/ios27/$p"
	else fail "build $BUILD has no cache patch list" "prepare-root-inputs.sh refuses without it (docs/ios27/UPDATING-IOS.md)"; fi
	if [ -f "$HERE/../builds/$BUILD-sbca.txt" ] && [ -f "$ROOT/userland/src/sbca-qc/$BUILD.h" ]; then ok "sbca's QuartzCore table for $BUILD"
	else fail "no sbca QuartzCore table for $BUILD (tools/ios27/builds/$BUILD-sbca.txt, userland/src/sbca-qc/$BUILD.h)" \
		"the compositor's library cannot be built for this build (docs/ios27/UPDATING-IOS.md)"; fi
fi

# ------------------------------------------------------------------------------------------------------------------ the Mac
head_ "The Mac"
if [ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ]; then ok "Apple silicon Mac, macOS $(sw_vers -productVersion 2>/dev/null)"
else fail "this is $(uname -s) $(uname -m): the root build needs an Apple silicon Mac (hdiutil, aea, Xcode)"; fi
free_gb=$(df -g "$ROOT" 2>/dev/null | awk 'NR==2 {print $4}')
if [ -n "${free_gb:-}" ]; then
	if [ "$free_gb" -ge 110 ]; then ok "$free_gb GB free on this checkout's volume (the whole build wants about 110)"
	elif [ "$free_gb" -ge 62 ]; then warn "$free_gb GB free on this checkout's volume: enough for the root build alone (62), not for everything (about 110)" \
		"the restore image is 10 GB, its three unpacked images 20 GB, the kernel build 4 GB, the root build wants 62 GB free when it starts"
	else fail "$free_gb GB free on this checkout's volume: build-full-root.sh stops under 62 GB (MIN_FREE_GB)"; fi
fi

# --------------------------------------------------------------------------------------------------- Xcode, Kernel Debug Kit
head_ "Xcode and the Kernel Debug Kit"
if [ -z "${DEVELOPER_DIR:-}" ]; then
	fail "DEVELOPER_DIR is not set" "Xcode 16.4 (Xcode_16.4.xip, Apple's developer downloads); it need not be the selected Xcode:" \
		"export DEVELOPER_DIR=/Applications/Xcode_16.4.app/Contents/Developer"
elif [ ! -d "$DEVELOPER_DIR" ]; then
	fail "DEVELOPER_DIR=$DEVELOPER_DIR is not a directory"
else
	xv=$(DEVELOPER_DIR=$DEVELOPER_DIR xcodebuild -version 2>/dev/null | awk 'NR==1 {print $2}')
	if [ "$xv" = 16.4 ]; then ok "Xcode 16.4 at DEVELOPER_DIR"
	elif [ -n "$xv" ]; then warn "DEVELOPER_DIR is Xcode $xv; the project builds with Xcode 16.4" "another Xcode has not been tried"
	else fail "DEVELOPER_DIR=$DEVELOPER_DIR: xcodebuild -version says nothing (is it an Xcode's Contents/Developer?)"; fi
	if DEVELOPER_DIR=$DEVELOPER_DIR xcrun --sdk iphoneos --show-sdk-path >/dev/null 2>&1; then ok "its iPhoneOS SDK"
	else fail "DEVELOPER_DIR's Xcode has no iPhoneOS SDK" "the S9's features in the root are built against it"; fi
fi
if [ -z "${KDKROOT:-}" ]; then
	fail "KDKROOT is not set (the kernel build stops without it)" \
		"Kernel Debug Kit 26.5, build 25F71 (Kernel_Debug_Kit_26.5_build_25F71.dmg, Apple's developer downloads, a free account):" \
		"unpack it with pkgutil --expand-full and export KDKROOT=<the .kdk directory>"
elif [ ! -d "$KDKROOT" ]; then fail "KDKROOT=$KDKROOT is not a directory"
else case $KDKROOT in *25F71*) ok "Kernel Debug Kit at KDKROOT (25F71)" ;; *) warn "KDKROOT=$KDKROOT does not look like build 25F71, the one the project uses" ;; esac; fi

# ------------------------------------------------------------------------------------------------------------------ the tools
head_ "Tools (on PATH)"
need() { # TOOL WHAT-STOPS HOW
	if have "$1"; then ok "$1"; else fail "no $1: $2" "$3"; fi
}
need git "nothing can be fetched" "xcode-select --install"
for t in jq gum xcodes cmake ninja; do need "$t" "the kernel build (make kernel) stops" "brew install $t"; done
need ipsw "fetch-apple-inputs.sh stops (blacktop's ipsw; 3.1.743 was used)" "https://github.com/blacktop/ipsw/releases (on PATH, or IPSW_TOOL=<path>)"
need aea "fetch-apple-inputs.sh cannot decrypt the OS images" "macOS 14 or later has /usr/bin/aea"
for t in unzip hdiutil sips xattr; do need "$t" "a step of the root or overlay build stops" "part of macOS"; done
if have adb; then ok "adb"; else warn "no adb: nothing can be installed on the phone (tools/ios27/s9/flash.sh); the build itself does not need it" "Android's platform-tools on PATH, or ADB=<path>"; fi
for t in bison flex; do
	if [ -x "/opt/homebrew/opt/$t/bin/$t" ]; then ok "Homebrew $t"; else warn "no Homebrew $t: build-overlay.sh's Mesa step stops (no picture without the overlay)" "brew install $t"; fi
done
if have meson; then ok meson; else warn "no meson: build-overlay.sh's Mesa step stops (no picture without the overlay)" "brew install meson"; fi
lv=$(/opt/homebrew/opt/llvm/bin/llvm-config --version 2>/dev/null || true)
case $lv in
23.*) ok "Homebrew LLVM $lv" ;;
'') warn "no Homebrew LLVM (/opt/homebrew/opt/llvm): the Metal compositor's host tools are not built" "brew install llvm (23 was used); or METAL=0 for the OpenGL ES compositor" ;;
*) warn "Homebrew LLVM is $lv; 23 was used for the Metal compositor's host tools" ;;
esac
if have go; then ok "go ($(go version 2>/dev/null | awk '{print $3}'))"
else warn "no go: the root is built WITHOUT the App Store's signer (sapd), or with a stale one from build/cache" \
	"tools/ios27/fullroot/steps.d/88-appstore.sh builds it only when go, cmake and ninja are all there, and says nothing otherwise" \
	"brew install go; or ENABLE_APPSTORE=0 to leave the App Store pieces out on purpose"; fi

head_ "Python (\$PY: a venv with numpy and ziglang)"
PYBIN=${PY:-}
if [ -z "$PYBIN" ]; then
	fail "PY is not set" "python3 -m venv venv && venv/bin/pip install numpy ziglang && export PY=\$PWD/venv/bin/python" \
		"(numpy: the rewrite of the instructions the S9's cores lack; ziglang: the loader's cross compiler, tools/ios27/s9/build-loader.sh)"
elif [ ! -x "$PYBIN" ]; then fail "PY=$PYBIN is not a program"
else
	for m in numpy ziglang; do
		if "$PYBIN" -c "import $m" >/dev/null 2>&1; then ok "\$PY has $m"; else fail "\$PY ($PYBIN) has no $m" "$PYBIN -m pip install $m"; fi
	done
fi

# ------------------------------------------------------------------------------------------------- the S9's device repository
head_ "The S9's device repository and its firmware (devices/starlte)"
DEV=$ROOT/devices/starlte
if [ ! -f "$DEV/device.conf" ]; then
	fail "devices/starlte is not checked out" "python3 tools/hakios-device.py sync starlte"
else
	want=$(awk '$1 == "device" {d = $2} d == "starlte" && $1 == "revision" {print $2; exit}' "$ROOT/devices/manifest.conf")
	got=$(git -C "$DEV" rev-parse HEAD 2>/dev/null || true)
	if [ -n "$want" ] && [ "$want" = "$got" ]; then ok "devices/starlte at the manifest's revision (${got:0:12})"
	else warn "devices/starlte is at ${got:0:12}, devices/manifest.conf names ${want:0:12}" "python3 tools/hakios-device.py sync starlte"; fi
	if [ -x "$DEV/tools/fetch-firmware.sh" ]; then
		out=$("$DEV/tools/fetch-firmware.sh" --offline --check 2>&1); rc=$?
		if [ $rc = 0 ]; then ok "vendor firmware: ${out#fetch-firmware: }"
		else fail "vendor firmware is incomplete (the root build and the boot image stop)" "$(printf '%s' "$out" | sed -n 1p)" \
			"the files are in scion-starlte since 20 Dec 2026: python3 tools/hakios-device.py sync starlte brings them;" \
			"or devices/starlte/tools/fetch-firmware.sh (from your own copy with --from DIR, else the pinned public vendor trees)"; fi
	else
		fail "no devices/starlte/tools/fetch-firmware.sh" "python3 tools/hakios-device.py sync starlte"
	fi
fi

# ---------------------------------------------------------------------------------------------------------- the restore image
head_ "Your restore image"
if [ -z "$IPSW" ]; then
	if [ -n "$BUILD" ]; then
		warn "no restore image named: not checked" "wanted: $(ios27_build_get "$BUILD" IPSW_NAME), $(ios27_build_get "$BUILD" IPSW_SIZE) bytes, from Apple's own servers" \
			"(Finder saves it, or: ipsw download ipsw --device $(ios27_build_get "$BUILD" PRODUCT) --build $BUILD); then doctor.sh <that file>"
	fi
elif [ ! -f "$IPSW" ]; then fail "no file $IPSW"
elif [ -n "$BUILD" ]; then
	wsize=$(ios27_build_get "$BUILD" IPSW_SIZE); size=$(stat -f %z "$IPSW" 2>/dev/null || stat -c %s "$IPSW")
	if [ -z "$wsize" ]; then ok "$IPSW ($size bytes; $BUILD.conf records no size)"
	elif [ "$size" = "$wsize" ]; then ok "$(basename "$IPSW"): $size bytes, the size $BUILD.conf records"
	else fail "$(basename "$IPSW") is $size bytes; build $BUILD's image is $wsize" \
		"another build's image, or a download that did not finish. fetch-apple-inputs.sh reads the build from its manifest and refuses another."; fi
	b=$(unzip -p "$IPSW" BuildManifest.plist 2>/dev/null | /usr/bin/python3 -c 'import plistlib,sys; print(plistlib.loads(sys.stdin.buffer.read())["ProductBuildVersion"])' 2>/dev/null || true)
	if [ "$b" = "$BUILD" ]; then ok "its BuildManifest says build $b"
	elif [ -n "$b" ]; then fail "its BuildManifest says build $b, not $BUILD" "IOS27_BUILD=$b if tools/ios27/builds/$b.conf exists ($(ios27_build_list))"
	else fail "it has no readable BuildManifest.plist: not an IPSW, or not complete"; fi
	wsha=$(ios27_build_get "$BUILD" IPSW_SHA256)
	if [ "${DOCTOR_HASH:-0}" = 1 ] && [ -n "$wsha" ]; then
		sha=$(shasum -a 256 "$IPSW" | cut -d' ' -f1)
		if [ "$sha" = "$wsha" ]; then ok "its SHA-256 is the one $BUILD.conf records"; else fail "its SHA-256 is $sha; $BUILD.conf records $wsha"; fi
	elif [ -n "$wsha" ]; then ok "SHA-256 not checked (DOCTOR_HASH=1 checks it against $BUILD.conf)"; fi
	if xattr -p com.apple.quarantine "$IPSW" >/dev/null 2>&1; then
		warn "it carries com.apple.quarantine (from the download)" "images taken from it are refused by build-root.sh until it is off: xattr -d com.apple.quarantine <file>"
	fi
fi

if [ -n "$INPUTS" ]; then
	head_ "Your inputs ($INPUTS)"
	if [ ! -d "$INPUTS" ]; then fail "no directory $INPUTS" "tools/ios27/s9/fetch-apple-inputs.sh IPSW $INPUTS"
	else
		for f in os.dmg systemos.dmg appos.dmg n104ap.adt; do
			if [ -f "$INPUTS/$f" ]; then ok "$f"; else fail "no $INPUTS/$f" "tools/ios27/s9/fetch-apple-inputs.sh IPSW $INPUTS"; fi
		done
		bi=$(ios27_build_of_inputs "$INPUTS")
		if [ -z "$bi" ]; then warn "$INPUTS/SOURCE.txt names no build (older inputs): taken as they are"
		elif [ "$bi" = "$BUILD" ]; then ok "the inputs are build $bi"
		else fail "the inputs are build $bi, the build asked for is $BUILD" "build-root.sh refuses the mixture: IOS27_BUILD=$bi, or fetch the inputs again"; fi
	fi
fi

printf '\n'
if [ $fails -gt 0 ]; then echo "doctor: $fails FAIL, $warns WARN: a step of the build stops as things are."; exit 1; fi
echo "doctor: no FAIL, $warns WARN. Next: docs/ios27/BUILD-27.3.md."
