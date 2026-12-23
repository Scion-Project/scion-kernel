#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 79-pvr-metal.sh ROOT : the PowerVR Metal driver for backboardd on the Pixel 10 (DEVICE=frankel only; the S9 has 80 to 83).
#   ENABLE_PVR_METAL=1   on. OFF by default: the root draws with CoreAnimation's software renderer (84-ca-software) until the GPU has
#                        drawn on the phone. 84 follows this switch, unless CA_SOFTWARE says otherwise.
#   PVR_METAL_FILES=DIR  the bundle: StarbiteMetal.bundle made by NATIVE_DRIVER=pvr tools/ios27/metal/mk-bundle27.sh, with its
#                        MANIFEST.sha256 beside it.
# backboardd is Apple's own arm64e program here, so a bundle of plain arm64, or one signed for 4 KB pages, is refused: dyld would not load it.
# The kernel's side: lga_gpu= (docs/pixel10-gpu.md) and "sbgl=0 sbmtl=1". NOT run on a phone, and not in QEMU, which has no such GPU.
set -euo pipefail
R=${1:?usage: 79-pvr-metal.sh ROOT}; H=$(cd "$(dirname "$0")" && pwd)
[[ ${DEVICE:-starlte} == frankel ]] || { echo "79-pvr-metal: not for ${DEVICE:-starlte}"; exit 0; }
L=$R/private/var/local
if [[ ${ENABLE_PVR_METAL:-0} != 1 ]]; then
	rm -f "$L/mtl2-native" "$L/mtl2-clients"
	rm -rf "$R/System/Library/Extensions/StarbiteMetal.bundle"
	echo "79-pvr-metal: off: software rendering (ENABLE_PVR_METAL=1 turns it on)"; exit 0
fi
F=${PVR_METAL_FILES:?79-pvr-metal: PVR_METAL_FILES=DIR with StarbiteMetal.bundle and MANIFEST.sha256}
for f in StarbiteMetal libpvr_metal.dylib; do
	got=$("${PY:-python3}" -I "$H/../macho-pages.py" "$F/StarbiteMetal.bundle/$f") || { echo "79-pvr-metal: $f: no good" >&2; exit 1; }
	[[ $got == "arm64e 16384" ]] || { echo "79-pvr-metal: $f is '$got', and backboardd takes only 'arm64e 16384'" >&2; exit 1; }
done
METAL_CA_FILES=$F ENABLE_METAL_CA=1 bash "$H/metal-ca/80-metal-ca.sh" "$R"
MTL2_NATIVE=1 bash "$H/82-mtl2-native.sh" "$R"
echo "79-pvr-metal: on; the boot arguments want lga_gpu=, sbgl=0 and sbmtl=1"
