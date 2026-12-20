#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 89-appsync.sh ROOT [undo] : UniXNU AppSync adapter (UniXNUAppSync.dylib + libunixnu-ldid.dylib + unixnu-appinst).
#   ENABLE_APPSYNC=0    off.   undo: dylibs, unixnu-appinst, and license directory removed.
#   APPSYNC_SKIP_LDID=1 skip fetching/building libunixnu-ldid.dylib (offline smoke builds).
# Loaded automatically by Scion XNU's file-gated compat injection (appsync=1 default; 0 disables).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 89-appsync APPSYNC

ARCH=${SCION_ARCH:-arm64}
PAGESIZE=${SCION_PAGE_SIZE:-4096}
DYLIB=/usr/lib/UniXNUAppSync.dylib
LDID_LIB=/usr/lib/libunixnu-ldid.dylib
APPINST=/usr/libexec/unixnu-appinst
LIC_DIR=/usr/libexec/appsync-licenses

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	local extra=()
	[[ ${APPSYNC_SKIP_LDID:-0} == 1 ]] && extra+=(--skip-ldid)
	feature_build /usr/bin/python3 "$FEATURE_SK/tools/ios27/appsync/build.py" \
		--output "$FEATURE_OUT" --arch "$ARCH" --pagesize "$PAGESIZE" "${extra[@]}" >/dev/null

	feature_put "$FEATURE_OUT/lib/UniXNUAppSync.dylib" "$R$DYLIB" 0755
	feature_put "$FEATURE_OUT/libexec/unixnu-appinst" "$R$APPINST" 0755
	if [[ -f $FEATURE_OUT/lib/libunixnu-ldid.dylib ]]; then
		feature_put "$FEATURE_OUT/lib/libunixnu-ldid.dylib" "$R$LDID_LIB" 0755
	fi
	if [[ -d $FEATURE_OUT/libexec/appsync-licenses ]]; then
		rm -rf "$R$LIC_DIR"
		cp -R "$FEATURE_OUT/libexec/appsync-licenses" "$R$LIC_DIR"
		[[ $EUID != 0 ]] || chown -R 0:0 "$R$LIC_DIR"
	fi
	feature_say "installed $DYLIB + $APPINST$([[ -f $R$LDID_LIB ]] && echo " + $LDID_LIB") ($ARCH, pagesize=$PAGESIZE)"
}

feature_undo() {
	rm -f "$R$DYLIB" "$R$LDID_LIB" "$R$APPINST"
	rm -rf "$R$LIC_DIR"
	feature_say "undone: AppSync adapter removed"
}

feature_main "$@"
