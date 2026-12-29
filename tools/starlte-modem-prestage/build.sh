#!/bin/bash
# SPDX-License-Identifier: MIT-0
# tools/starlte-modem-prestage/build.sh TEMPLATE.img OUT.img [boot-args...]
#
# The Galaxy S9's iOS 16.5 BOOT image with the modem's pre-stage in front (docs/devices/starlte-cellular.md):
#   S-Boot -> the S-Boot loader with cppre.c (the modem's image put in place and checked by the secure world) -> the usual
#   kernel slot (BootShim, UEFI, payload) -> loader.efi -> XNU, told the result by cp_pre=N.
# The UEFI's payload otherwise lands at 0xF0000000, which is the modem's memory: here the shim, the UEFI and loader.efi are
# rebuilt or patched in a work directory to use NEW_BASE instead. The repository's own files are not changed.
#
# TEMPLATE.img: a BOOT or RECOVERY image of this phone (TWRP's will do), for the header and the device tree. Yours: not here.
# KERNEL (hakios-kernel), ROOT (userland/root.apfs), WORK (build/starlte-modem-prestage), NEW_BASE (0xE4000000).
# Only writes files under WORK, and OUT.img. Flashes nothing.
set -euo pipefail
[ $# -ge 2 ] || { sed -n '3,15p' "$0"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
R=$(cd "$HERE/../.." && pwd)
TEMPLATE=$(realpath "$1"); OUT=$(realpath -m "$2"); shift 2
export NEW_BASE=${NEW_BASE:-0xE4000000}
KERNEL=$(realpath "${KERNEL:-$R/hakios-kernel}")
ROOT=$(realpath "${ROOT:-$R/userland/root.apfs}")
W=$(realpath -m "${WORK:-$R/build/starlte-modem-prestage}")
PRE=$R/devices/starlte/prebuilt
mkdir -p "$W"

# 1. the UEFI, the shim and loader.efi with the payload's landing place moved off the modem's memory
python3 "$HERE/patch-uefi-payload.py" "$PRE/SILICIUM_UEFI.fd" "$W/SILICIUM_UEFI.fd" "$NEW_BASE" | tail -1
python3 - "$PRE/BootShim.bin" "$W/BootShim.bin" <<'PY'
import os, struct, sys
base = int(os.environ['NEW_BASE'], 0)
s = bytearray(open(sys.argv[1], 'rb').read())
assert len(s) == 176 and struct.unpack_from('<I', s, 0x84)[0] == 0xd2be0005, 'not the BootShim this was written for'
struct.pack_into('<I', s, 0x84, (0xd2be0005 & ~(0xFFFF << 5)) | ((base >> 16) << 5))       # mov x5, #base
open(sys.argv[2], 'wb').write(s)
PY
[ -f "$R/xnuloader/identity.h" ] || "$R/xnuloader/mkidentity.sh"     # (made from sysimage/, which the copy below is not next to)
rm -rf "$W/ldr" && cp -a "$R/xnuloader" "$W/ldr" && rm -f "$W/ldr/loader.efi" "$W/ldr/loader.obj"
python3 - "$W/ldr/loader.c" <<'PY'
import os, sys
p = sys.argv[1]; t = open(p, encoding='utf8').read()
a = '#define PAYLOAD_BASE        0xF0000000ULL'
assert t.count(a) == 1, 'loader.c: PAYLOAD_BASE not found'
open(p, 'w', encoding='utf8').write(t.replace(a, '#define PAYLOAD_BASE        %sULL' % os.environ['NEW_BASE']))
PY
(cd "$W/ldr" && SCION_SPLASH_DIR=$(cd "$R" && python3 tools/xnu-tree.py added ios-16.5)/osfmk/console bash build.sh) > "$W/loader.log" 2>&1 ||
	{ tail -20 "$W/loader.log"; exit 1; }

# 2. the kernel slot, as devices/starlte/mkimage.sh makes it, with those three
T=$W/tree
rm -rf "$T" && mkdir -p "$T/devices/starlte/prebuilt"
cp "$R/mkxnuimg.py" "$T/"
cp "$PRE/mkbootimg.py" "$PRE/ramdisk" "$W/BootShim.bin" "$W/SILICIUM_UEFI.fd" "$T/devices/starlte/prebuilt/"
cd "$R"
# cp_pre=0 first: the loader cuts a line that is too long at its end, and without cp_pre the modem is left alone
LINE="loader_return_after=0 cp_pre=0 epoch=$(date +%s) $(python3 tools/hakios-config.py args --with "$*")"
[ $(( ${#LINE} + 110 )) -le 607 ] || { echo "the command line is too long: ${#LINE} and about 110 of the loader's, 607 at most"; exit 1; }
python3 xnuloader/mkpayload.py -o "$W/payload.bin" loader.efi="$W/ldr/loader.efi" kernel="$KERNEL" ramdisk="$ROOT" --cmdline "$LINE" > /dev/null
UEFI_TARGET=starlte python3 "$T/mkxnuimg.py" -p "$W/payload.bin" -o "$W/inner.img" | tail -1

# 3. the pre-stage: the S-Boot loader with cppre.c and one call to it
P=$W/pre
rm -rf "$P" && cp -a "$R/xnuloader/sboot" "$P" && rm -rf "$P/out"
cp "$HERE/cppre.c" "$R/drivers/modem/hakios.ext4ro.h" "$P/"
(cd "$P" && python3 "$HERE/hook.py" && CROSS=${CROSS:-aarch64-linux-gnu-} sh build.sh) > "$W/pre.log" 2>&1 || { tail -20 "$W/pre.log"; exit 1; }

# 4. the loader with the slot behind it, in the template's header
python3 "$HERE/pack.py" "$P/out/xnu_boot.Image" "$W/inner.img" "$TEMPLATE" "$OUT"
