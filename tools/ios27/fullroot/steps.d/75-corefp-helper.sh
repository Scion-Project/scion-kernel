#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 75-corefp-helper.sh ROOT [undo] : UniXNU pure-arm64 software FairPlay helper daemon (unixnu-corefp-helper).
#   ENABLE_COREFP_HELPER=0  off.   undo: binary, LaunchDaemon and staged libs removed.
#   COREFP_LIB_DIR=DIR      optional local directory containing user-supplied Android libCoreFP.so (+ deps)
#                           staged via tools/ios27/corefp-helper/stage-corefp.py (never committed to git).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 75-corefp-helper COREFP_HELPER

BIN=/usr/libexec/unixnu-corefp-helper
DAEMON_HELPER="$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py"
LIB_DST=/private/var/db/unixnu-corefp/lib
PAGESIZE=${SCION_PAGE_SIZE:-4096}

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build /usr/bin/python3 "$FEATURE_SK/tools/ios27/corefp-helper/build.py" \
		"$FEATURE_OUT" ios27 --pagesize "$PAGESIZE" >/dev/null
	[[ $(lipo -archs "$FEATURE_OUT/bin/unixnu-corefp-helper") == arm64 ]] || \
		feature_die "unixnu-corefp-helper is not pure arm64"
	feature_put "$FEATURE_OUT/bin/unixnu-corefp-helper" "$R$BIN" 0755
	install -d -m 0755 "$R/private/var/db/unixnu-corefp" "$R$LIB_DST"
	[[ $EUID != 0 ]] || chown 0:0 "$R/private/var/db/unixnu-corefp" "$R$LIB_DST"
	if [[ -n ${COREFP_LIB_DIR:-} && -d ${COREFP_LIB_DIR} ]]; then
		local n=0 f
		for f in libCoreFP.so libCoreADI.so libFPDIFor3P.so libCoreLSKD.so libstoreapi.so libc++_shared.so; do
			if [[ -f $COREFP_LIB_DIR/$f ]]; then
				feature_put "$COREFP_LIB_DIR/$f" "$R$LIB_DST/$f" 0644
				n=$((n + 1))
			fi
		done
		feature_say "staged $n user-supplied CoreFP ELF libraries into $LIB_DST"
	fi
	/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_OUT/daemons/org.unixnu.corefp-helper.plist" | sed "s/^/$FEATURE: /"
	feature_say "$BIN installed (pure arm64, pagesize=$PAGESIZE)"
}

feature_undo() {
	/usr/bin/python3 "$DAEMON_HELPER" "$R" org.unixnu.corefp-helper --undo | sed "s/^/$FEATURE: /"
	rm -f "$R$BIN"
	rm -rf "$R$LIB_DST"
	rmdir "$R/private/var/db/unixnu-corefp" 2>/dev/null || true
	feature_say "undone: $BIN and LaunchDaemon removed"
}

feature_main "$@"
