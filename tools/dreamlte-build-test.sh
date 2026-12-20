#!/bin/bash
# SPDX-License-Identifier: MIT-0
# tools/dreamlte-build-test.sh: the Galaxy S8 (devices/dreamlte, Exynos 8895) builds, as far as a Linux host without Apple's SDK
# takes it (check.yml; scion-ci/check-linux). Scion has no S8: this is what says the port still holds together.
#
#   1. make dreamlte_defconfig's configuration: made, checked, its boot-arguments read (the ios-16.5 profile, the Exynos 8895's
#      table, the phone's own drivers), and the S9's (starlte_defconfig) still made and checked beside it
#   2. the loader, xnuloader/build.sh, with the placeholder identity (no IPSW): loader.efi has the S8's platform in it
#   3. the payload (xnuloader/mkpayload.py) of that loader, a made-up kernel and root, and the configuration's command line
#   4. the boot image (mkxnuimg.py, target dreamlte) around it, with a made-up UEFI and boot shim: the S8's packing, the
#      shim's image size covering the payload (needs the S9's device repository for mkbootimg.py: skipped, and said, without it)
#
# The kernel itself is built on the Mac (make dreamlte_defconfig kernel): Apple's SDK and ld64 are not on this host.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/dreamlte-build.XXXXXX")
trap 'rm -rf "$T"' EXIT
fail() { echo "FAIL $*"; exit 1; }
ok() { echo "ok   $*"; }

# ---- 1. the configuration -------------------------------------------------------------------------------------------------
cfg() { python3 "$ROOT/tools/hakios-config.py" --root "$ROOT" --config "$T/$1.config" "${@:2}"; }
cfg dreamlte defconfig dreamlte >/dev/null || fail "make dreamlte_defconfig"
cfg dreamlte check >/dev/null || fail "dreamlte's .config does not check"
grep -q '^CONFIG_DEVICE="dreamlte"$' "$T/dreamlte.config" || fail "CONFIG_DEVICE is not dreamlte"
grep -q '^CONFIG_SOC="exynos8895"$' "$T/dreamlte.config" || fail "CONFIG_SOC is not exynos8895"
ARGS=$(cfg dreamlte args) || fail "dreamlte's boot-arguments"
case " $ARGS " in *" cpus=8 "*) ;; *) fail "dreamlte's line has no cpus=8: $ARGS" ;; esac
ok "dreamlte_defconfig: $(grep -c '^CONFIG_HAKIOS_.*=y' "$T/dreamlte.config") drivers built, line: $ARGS"
grep -q '^[[:space:]]profile[[:space:]]*ios-16.5$' "$ROOT/devices/dreamlte/device.conf" || fail "device.conf does not name the ios-16.5 profile"
if [ -d "$ROOT/devices/starlte/configs" ]; then
	cfg starlte defconfig starlte >/dev/null && cfg starlte check >/dev/null || fail "the S9's starlte_defconfig no longer makes or checks"
	grep -q '^CONFIG_SOC="exynos9810"$' "$T/starlte.config" || fail "the S9's CONFIG_SOC moved"
	ok "starlte_defconfig still made and checked (exynos9810)"
fi

# ---- 2. the loader --------------------------------------------------------------------------------------------------------
CLANG=${CLANG:-$(command -v clang || command -v clang-18 || true)}
LLD_LINK=${LLD_LINK:-$(command -v lld-link || command -v lld-link-18 || true)}
[ -n "$CLANG" ] && [ -n "$LLD_LINK" ] || fail "clang and lld-link are needed for the loader"
cp -R "$ROOT/xnuloader" "$T/xnuloader"
rm -f "$T/xnuloader/identity.h" "$T/xnuloader/loader.efi" "$T/xnuloader/loader.obj"
SPLASH=$(python3 "$ROOT/tools/xnu-tree.py" added ios-16.5)/osfmk/console
(cd "$T/xnuloader" && PLACEHOLDER=1 ./mkidentity.sh >/dev/null &&
	CLANG="$CLANG" LLD_LINK="$LLD_LINK" SCION_SPLASH_DIR="$SPLASH" ./build.sh >"$T/loader.log" 2>&1) ||
	{ tail -20 "$T/loader.log"; fail "the loader does not build"; }
grep -aq 'dreamlte' "$T/xnuloader/loader.efi" || fail "loader.efi has no dreamlte platform"
grep -aq 'abox_rmem' "$T/xnuloader/loader.efi" || fail "loader.efi has not the S8's kept-out regions"
ok "loader.efi built with the S8's platform ($(wc -c <"$T/xnuloader/loader.efi") bytes)"

# ---- 3. the payload -------------------------------------------------------------------------------------------------------
head -c 65536 /dev/urandom >"$T/kernel"
head -c 4096 /dev/zero >"$T/root.apfs"
LINE="loader_return_after=120 loader_platform=dreamlte $ARGS"
python3 "$ROOT/xnuloader/mkpayload.py" -o "$T/payload" --no-version loader.efi="$T/xnuloader/loader.efi" kernel="$T/kernel" \
	ramdisk="$T/root.apfs" --cmdline "$LINE" >/dev/null || fail "mkpayload.py"
[ "$(head -c 4 "$T/payload")" = XNUP ] || fail "the payload is not an XNUP container"
grep -aq 'loader_platform=dreamlte' "$T/payload" || fail "the payload's line does not name dreamlte"
ok "payload: $(wc -c <"$T/payload") bytes, loader_platform=dreamlte on its line"

# ---- 4. the boot image ----------------------------------------------------------------------------------------------------
MKBOOTIMG=$ROOT/devices/starlte/prebuilt/mkbootimg.py
if [ ! -f "$MKBOOTIMG" ]; then
	echo "skip the boot image: no devices/starlte/prebuilt/mkbootimg.py (tools/hakios-device.py sync starlte)"
	exit 0
fi
mkdir -p "$T/img/devices/dreamlte/prebuilt"
cp "$ROOT/mkxnuimg.py" "$T/img/"
P=$T/img/devices/dreamlte/prebuilt
cp "$MKBOOTIMG" "$P/mkbootimg.py"
head -c 2097152 /dev/zero >"$P/SILICIUM_UEFI.fd"
head -c 4096 /dev/zero >"$P/ramdisk"
# a made-up arm64 Image header: the shim's image size (bytes 16-23) is what mkxnuimg.py sets, its magic at 56
python3 - "$P/BootShim.bin" <<'EOF'
import struct, sys
h = bytearray(4096)
h[56:60] = b'ARMd'
open(sys.argv[1], 'wb').write(bytes(h))
EOF
(cd "$T/img" && UEFI_TARGET=dreamlte python3 mkxnuimg.py -p "$T/payload" -o "$T/xnu-dreamlte.img" >"$T/img.log" 2>&1) ||
	{ cat "$T/img.log"; fail "mkxnuimg.py does not pack dreamlte"; }
python3 - "$T/xnu-dreamlte.img" "$T/payload" <<'EOF' || fail "the boot image"
import struct, sys
img = open(sys.argv[1], 'rb').read()
assert img[:8] == b'ANDROID!', 'not an Android boot image'
ksize, = struct.unpack_from('<I', img, 8)
page, = struct.unpack_from('<I', img, 36)
kernel = img[page:page + ksize]
assert kernel[56:60] == b'ARMd', 'the shim is not first'
size, = struct.unpack_from('<Q', kernel, 16)
assert size >= len(kernel), 'the shim says less than the image it starts (%#x < %#x)' % (size, len(kernel))
assert open(sys.argv[2], 'rb').read() in kernel, 'the payload is not in the image'
EOF
ok "boot image: $(wc -c <"$T/xnu-dreamlte.img") bytes, shim + UEFI + payload as mkxnuimg.py packs dreamlte"
