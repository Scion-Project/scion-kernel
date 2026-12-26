#!/bin/bash
# SPDX-License-Identifier: MIT-0
# tools/starlte-abox-firmware.sh DIR: ABOX's own firmware built into the iOS 16.5 kernel, for calls (abox_fw=1).
#
# DIR holds the files of YOUR phone's /vendor/firmware (for example, in TWRP with Vendor mounted read only:
#   adb pull /vendor/firmware/calliope_sram.bin DIR/   and so on for the names below).
# They are Samsung's: they are not in this repository, and a kernel built with them is not to be passed on.
# Writes one header, hakios.abox_fw_images.h, into the kernel's source tree (made by xnu/apply.sh, not tracked); then
# `make kernel`. Without that header the kernel builds as well, and abox_fw=1 says that the images are not there.
set -euo pipefail
[ $# -eq 1 ] || { sed -n '3,11p' "$0"; exit 2; }
D=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
T=$(OS_PROFILE_QUIET=1 python3 tools/os-profile.py get src)
[ -d "$T/bsd/dev" ] || { echo "no kernel source at $T: run xnu/apply.sh first"; exit 1; }
for f in calliope_sram calliope_dram calliope_iva AP_AUDIO_SLSI APBargeIn_AUDIO_SLSI SoundBoosterParam APDV_AUDIO_SLSI APBiBF_AUDIO_SLSI; do
	[ -s "$D/$f.bin" ] || { echo "missing: $D/$f.bin"; exit 1; }
done
printf '/* made by tools/starlte-abox-firmware.sh */\n#define FW_DIR "%s/"\n' "$D" > "$T/bsd/dev/hakios.abox_fw_images.h"
# make does not know that a header now exists which was not there before: have the driver compiled again
[ ! -f "$T/bsd/dev/hakios.abox_fw.h" ] || touch "$T/bsd/dev/hakios.abox_fw.h"
echo "written $T/bsd/dev/hakios.abox_fw_images.h (images from $D)"
