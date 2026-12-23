#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 93-phone.sh ROOT [undo] : calls and texts from the Pixel 10's modem (docs/pixel10-cellular.md): tools/ios27/phone/build.sh builds
# scion-phoned and ph.dylib with the builder's Xcode, tools/ios27/phone/67-phoned.sh installs them, and ph.dylib is recorded for
# insertion into callservicesd, InCallService and imagent (make-boot-image.sh then adds it to sweetinject=).
#   ENABLE_PHONE=1  on. OFF BY DEFAULT: nothing of it has run on a phone, and EMERGENCY CALLS DO NOT WORK with it. On the root it
#                   still does nothing until somebody writes /private/var/local/scion-phone.conf.
#   undo: 67-phoned.sh undo and the record.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
export ENABLE_PHONE=${ENABLE_PHONE:-0}
feature_setup 93-phone PHONE
P=$FEATURE_SK/tools/ios27/phone
LIB=/usr/lib/ph.dylib

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build sh "$P/build.sh" "$FEATURE_OUT" >/dev/null
	[[ -f $FEATURE_OUT/scion-phoned && -f $FEATURE_OUT/ph.dylib ]] || feature_die "build.sh made no scion-phoned or ph.dylib"
	bash "$P/67-phoned.sh" "$R" "$FEATURE_OUT" add
	feature_inject "$LIB" callservicesd InCallService imagent
	feature_say "scion-phoned and its job com.scion.phoned, $LIB to be inserted into callservicesd, InCallService and imagent. NO EMERGENCY CALLS"
}

feature_undo() {
	feature_uninject "$LIB"
	bash "$P/67-phoned.sh" "$R" "" undo
	feature_say "undone"
}

feature_main "$@"
