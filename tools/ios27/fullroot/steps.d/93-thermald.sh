#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 93-thermald.sh ROOT [undo] : the phone's heat told to iOS (DEVICE=frankel only: the S9's kernel gives no pressure).
# The kernel's thermal driver (lga_thermal=2 and up, docs/pixel10-thermal.md) slows the cores by itself; thermald passes its pressure on
# as com.apple.system.thermalpressurelevel, which apps see as ProcessInfo.thermalState. It protects nothing: without it the phone is as
# safe as with it, and iOS does not know. With a kernel that has no thermal service running it says so in its log and ends.
#   ENABLE_THERMALD=0  off.   undo: the program and its job taken off. NOT run on a phone.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
[[ ${DEVICE:-starlte} == frankel ]] || { echo "93-thermald: not for ${DEVICE:-starlte}"; exit 0; }
feature_setup 93-thermald THERMALD
BIN=/usr/libexec/scion-thermald
JOBS=$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build env SCION_ARCH="${SCION_ARCH:-arm64e}" SCION_PAGE_SIZE="${SCION_PAGE_SIZE:-16384}" \
		bash "$FEATURE_SK/tools/ios27/thermald/build.sh" "$FEATURE_OUT" >/dev/null
	feature_put "$FEATURE_OUT/bin/scion-thermald" "$R$BIN" 0755
	/usr/bin/python3 "$JOBS" "$R" "$FEATURE_OUT/daemons/org.scion.thermald.plist" | sed "s/^/$FEATURE: /"
	feature_say "$BIN installed and started by launchd"
}

feature_undo() {
	/usr/bin/python3 "$JOBS" "$R" org.scion.thermald --undo | sed "s/^/$FEATURE: /"
	rm -f "$R$BIN"
	feature_say "undone"
}

feature_main "$@"
