#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 88-appstore.sh ROOT [undo] : HakiOS App Store, Mescal/PAT, FairPlay MIG, Activation dylibs + scion-fairplayd + on-device sapd.
#   ENABLE_APPSTORE=0    off.   undo: all dylibs, scion-fairplayd, sapd binary/cache, and LaunchDaemons removed.
#   SAPD_DIR=DIR         optional prebuilt sapd directory (sapd-ios + sap-cache/apple-assets-v2). If unset and
#                        go+cmake+ninja are available, sapd is auto-built once into build/cache/sapd.
#   APPSTORE_SKIP_SAPD=1 skip auto-building sapd (offline smoke builds).
# Loaded automatically by Scion XNU's file-gated compat injection (appstore-compat=1 default; 0 disables).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 88-appstore APPSTORE

ARCH=${SCION_ARCH:-arm64}
PAGESIZE=${SCION_PAGE_SIZE:-4096}
DAEMON_HELPER="$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py"
FAIRPLAYD_BIN=/usr/libexec/scion-fairplayd
SAPD_DST=/private/var/db/scion-sapd
SAPD_CACHE="$FEATURE_SK/build/cache/sapd"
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

	feature_put "$FEATURE_OUT/bin/scion-fairplayd" "$R$FAIRPLAYD_BIN" 0755
	/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_SK/tools/ios27/appstore/org.scion.fairplayd.plist" | sed "s/^/$FEATURE: /"

	local sapd_src=${SAPD_DIR:-}
	if [[ -z $sapd_src && ${APPSTORE_SKIP_SAPD:-0} != 1 ]]; then
		local sapd_stamp=""
		sapd_stamp=$(cat \
			"$FEATURE_SK/tools/ios27/appstore/sapd/main.go" \
			"$FEATURE_SK/tools/ios27/appstore/sapd/build-ios.sh" \
			"$FEATURE_SK/tools/ios27/apple-services/apple-roots.pem" \
			| (command -v sha256sum >/dev/null 2>&1 && sha256sum || shasum -a 256) | awk '{print $1}')
		if [[ -f $SAPD_CACHE/sapd-ios && -f $SAPD_CACHE/.sapd-stamp && "$(cat "$SAPD_CACHE/.sapd-stamp")" == "$sapd_stamp" ]]; then
			sapd_src=$SAPD_CACHE
		elif command -v go >/dev/null 2>&1 && command -v cmake >/dev/null 2>&1 && command -v ninja >/dev/null 2>&1; then
			feature_say "auto-building on-device sapd into $SAPD_CACHE"
			feature_as_builder rm -rf "$SAPD_CACHE"
			feature_as_builder mkdir -p "$(dirname "$SAPD_CACHE")"
			if feature_as_builder "$FEATURE_SK/tools/ios27/appstore/sapd/build-ios.sh" "$SAPD_CACHE" >/dev/null; then
				feature_as_builder sh -c 'printf "%s\n" "$1" > "$2"' _ "$sapd_stamp" "$SAPD_CACHE/.sapd-stamp"
				sapd_src=$SAPD_CACHE
			else
				feature_say "warning: sapd auto-build failed; continuing with dylibs + scion-fairplayd (set SAPD_DIR manually)"
			fi
		fi
	fi

	if [[ -n $sapd_src && -f $sapd_src/sapd-ios ]]; then
		local asset_src="$sapd_src/sap-cache/apple-assets-v2"
		local asset_dst="$R$SAPD_DST/sapd-home/Library/Caches/ipatool/sap/apple-assets-v2"
		feature_put "$sapd_src/sapd-ios" "$R$SAPD_DST/sapd-ios" 0755
		install -d -m 0755 "$asset_dst"
		[[ $EUID != 0 ]] || chown -R 0:0 "$R$SAPD_DST"
		if [[ -d $asset_src ]]; then
			local f
			for f in CommerceKit CommerceCore CoreFP CoreFP.icxs; do
				[[ -f $asset_src/$f ]] && feature_put "$asset_src/$f" "$asset_dst/$f" 0644
			done
		fi
		/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_SK/tools/ios27/appstore/sapd/org.scion.sapd.plist" | sed "s/^/$FEATURE: /"
		feature_say "installed App Store dylibs + scion-fairplayd + sapd ($SAPD_DST/sapd-ios)"
	else
		feature_say "installed App Store dylibs + scion-fairplayd ($ARCH, pagesize=$PAGESIZE); sapd skipped"
	fi
}

feature_undo() {
	/usr/bin/python3 "$DAEMON_HELPER" "$R" org.scion.sapd --undo | sed "s/^/$FEATURE: /"
	/usr/bin/python3 "$DAEMON_HELPER" "$R" org.scion.fairplayd --undo | sed "s/^/$FEATURE: /"
	local lib
	for lib in "${LIBS[@]}"; do
		rm -f "$R$lib"
	done
	rm -f "$R$FAIRPLAYD_BIN"
	rm -rf "$R$SAPD_DST"
	feature_say "undone: App Store dylibs, scion-fairplayd, and sapd removed"
}

feature_main "$@"
