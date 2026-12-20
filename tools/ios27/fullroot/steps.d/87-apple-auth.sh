#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 87-apple-auth.sh ROOT [undo] : UniXNU Apple ID, iCloud & APNs compatibility suite + on-device unixnu-anisetted.
#   ENABLE_APPLE_AUTH=0   off.   undo: dylib, anisetted binary, and LaunchDaemon removed.
#   APPLE_AUTH_OFFLINE=1  skip fetching/building unixnu-anisetted (install dylib only).
#   APNS_IDENTITY_P12=F   optional user-minted PKCS#12 APNs identity staged at /private/var/db/unixnu-auth/apns_identity.p12.
# Loaded automatically by Scion XNU's file-gated compat injection (ios-auth-compat=1 default; 0 disables).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 87-apple-auth APPLE_AUTH

ARCH=${SCION_ARCH:-arm64}
PAGESIZE=${SCION_PAGE_SIZE:-4096}
LIB=/usr/lib/libunixnu_ios_auth_compat.dylib
BIN=/usr/libexec/unixnu-anisetted
CHECK_BIN=/usr/local/bin/scion-apple-check
STATE_DIR=/private/var/db/unixnu-auth
DAEMON_HELPER="$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py"

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	local extra=()
	[[ ${APPLE_AUTH_OFFLINE:-0} == 1 ]] && extra+=(--skip-anisetted)
	feature_build /usr/bin/python3 "$FEATURE_SK/tools/ios27/apple-auth-compat/build.py" \
		"$FEATURE_OUT" ios27 --arch "$ARCH" --pagesize "$PAGESIZE" "${extra[@]}" >/dev/null

	feature_put "$FEATURE_OUT/lib/libunixnu_ios_auth_compat.dylib" "$R$LIB" 0755
	feature_put "$FEATURE_SK/tools/ios27/apple-services/scion-apple-check.sh" "$R$CHECK_BIN" 0755
	install -d -m 0755 "$R$STATE_DIR" "$R$STATE_DIR/adi"
	[[ $EUID != 0 ]] || chown 0:0 "$R$STATE_DIR" "$R$STATE_DIR/adi"

	if [[ -f $FEATURE_OUT/bin/unixnu-anisetted ]]; then
		feature_put "$FEATURE_OUT/bin/unixnu-anisetted" "$R$BIN" 0755
		/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_OUT/daemons/org.unixnu.anisetted.plist" | sed "s/^/$FEATURE: /"
	fi
	if [[ -n ${APNS_IDENTITY_P12:-} && -f ${APNS_IDENTITY_P12} ]]; then
		feature_put "$APNS_IDENTITY_P12" "$R$STATE_DIR/apns_identity.p12" 0600
		if [[ -n ${APNS_IDENTITY_PASS:-} && -f ${APNS_IDENTITY_PASS} ]]; then
			feature_put "$APNS_IDENTITY_PASS" "$R$STATE_DIR/apns_identity.pass" 0600
		fi
		feature_say "staged user-minted APNs identity in $STATE_DIR"
	fi
	feature_say "installed $LIB$([[ -f $R$BIN ]] && echo " + $BIN") ($ARCH, pagesize=$PAGESIZE)"
}

feature_undo() {
	/usr/bin/python3 "$DAEMON_HELPER" "$R" org.unixnu.anisetted --undo | sed "s/^/$FEATURE: /"
	rm -f "$R$LIB" "$R$BIN" "$R$CHECK_BIN" "$R$STATE_DIR/apns_identity.p12" "$R$STATE_DIR/apns_identity.pass"
	rmdir "$R$STATE_DIR/adi" "$R$STATE_DIR" 2>/dev/null || true
	feature_say "undone: Apple Auth compat suite removed"
}

feature_main "$@"
