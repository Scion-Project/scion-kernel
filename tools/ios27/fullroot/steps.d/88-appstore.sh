#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 88-appstore.sh ROOT [undo] : HakiOS App Store, Mescal/PAT, FairPlay MIG, Activation dylibs + on-device sapd.
#   ENABLE_APPSTORE=0  off.   undo: all dylibs, sapd binary/cache, and org.scion.sapd LaunchDaemon removed.
#   SAPD_DIR=DIR       directory produced by tools/ios27/appstore/sapd/build-ios.sh (sapd-ios + sap-cache/apple-assets-v2).
#                      If unset, dylibs still install (PAT fast-fail, bag/storefront, activation, FairPlay fast-fail)
#                      and sapd can be built and staged separately.
# Loaded automatically by Scion XNU's file-gated compat injection (appstore-compat=1 default; 0 disables).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 88-appstore APPSTORE

ARCH=${SCION_ARCH:-arm64}
PAGESIZE=${SCION_PAGE_SIZE:-4096}
DAEMON_HELPER="$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py"
SAPD_DST=/private/var/db/scion-sapd
LIBS=(
	/usr/lib/libscion_mescal.dylib
	/usr/lib/libscion_store.dylib
	/usr/lib/libscion_fairplay.dylib
	/usr/lib/libscion_mad.dylib
)

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build bash "$FEATURE_SK/tools/ios27/appstore/build.sh" \
		"$FEATURE_OUT" --arch "$ARCH" --pagesize "$PAGESIZE" >/dev/null

	local lib base
	for lib in "${LIBS[@]}"; do
		base=$(basename "$lib")
		feature_put "$FEATURE_OUT/lib/$base" "$R$lib" 0755
	done

	if [[ -n ${SAPD_DIR:-} && -f $SAPD_DIR/sapd-ios ]]; then
		local asset_src="$SAPD_DIR/sap-cache/apple-assets-v2"
		local asset_dst="$R$SAPD_DST/sapd-home/Library/Caches/ipatool/sap/apple-assets-v2"
		feature_put "$SAPD_DIR/sapd-ios" "$R$SAPD_DST/sapd-ios" 0755
		install -d -m 0755 "$asset_dst"
		[[ $EUID != 0 ]] || chown -R 0:0 "$R$SAPD_DST"
		if [[ -d $asset_src ]]; then
			local f
			for f in CommerceKit CommerceCore CoreFP CoreFP.icxs; do
				[[ -f $asset_src/$f ]] && feature_put "$asset_src/$f" "$asset_dst/$f" 0644
			done
		fi
		/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_SK/tools/ios27/appstore/sapd/org.scion.sapd.plist" | sed "s/^/$FEATURE: /"
		feature_say "installed App Store dylibs + sapd ($SAPD_DST/sapd-ios)"
	else
		feature_say "installed App Store dylibs ($ARCH, pagesize=$PAGESIZE); set SAPD_DIR to also stage sapd-ios"
	fi
}

feature_undo() {
	/usr/bin/python3 "$DAEMON_HELPER" "$R" org.scion.sapd --undo | sed "s/^/$FEATURE: /"
	local lib
	for lib in "${LIBS[@]}"; do
		rm -f "$R$lib"
	done
	rm -rf "$R$SAPD_DST"
	feature_say "undone: App Store dylibs and sapd removed"
}

feature_main "$@"
