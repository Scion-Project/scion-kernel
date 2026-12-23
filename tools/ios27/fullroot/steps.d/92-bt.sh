#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 92-bt.sh ROOT [undo] : iOS's own Bluetooth on the Pixel 10's root (DEVICE=frankel only; the S9 has 92-audio-bt, with its sound).
# Off unless ENABLE_BT=1, for the kernel's side is (lga_bt=7 lga_bt_power=1, docs/pixel10-bluetooth.md) and bluetoothd starts over and
# over without it. tools/ios27/audio-bt/build.sh builds hakios-inject and the two Bluetooth libraries (BT_ONLY=1: arm64e as the
# compiler makes it, 16 KB pages), and 60-audio-bt.sh puts them on the root with BlueTool's scripts, bluetoothd's overrides and the
# jobs com.apple.bluetoothd and com.apple.BlueTool. No patch goes in: the kernel reads the phone's own from its vendor partition.
#   BT_SOUND=1      audiomxd's job and /System/Library/Audio too (OS_MNT, if the root lacks them): sound to headphones. Off: what
#                   audiomxd does on this phone without a speaker's driver is not known
#   ENABLE_BT=1     on.   undo: everything taken off again, the jobs back where they were
# NOT run on a phone.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
[[ ${DEVICE:-starlte} == frankel ]] || { echo "92-bt: not for ${DEVICE:-starlte}"; exit 0; }
export ENABLE_BT=${ENABLE_BT:-0} BT_ONLY=1 BT_SOUND=${BT_SOUND:-0}
feature_setup 92-bt BT
AB=$FEATURE_SK/tools/ios27/audio-bt

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build env OUT="$FEATURE_OUT" BT_ONLY=1 SCION_PAGE_SIZE="${SCION_PAGE_SIZE:-16384}" bash "$AB/build.sh" >/dev/null
	AUDIO_BT=1 FILES=$FEATURE_OUT bash "$AB/60-audio-bt.sh" "$R"
	feature_say "hakios-inject, the Bluetooth libraries and BlueTool's scripts built and installed, bluetoothd and BlueTool in launchd.plist$([[ $BT_SOUND == 0 ]] || echo ', and audiomxd')"
}

feature_undo() {
	bash "$AB/60-audio-bt.sh" "$R" undo
	feature_say "undone"
}

feature_main "$@"
