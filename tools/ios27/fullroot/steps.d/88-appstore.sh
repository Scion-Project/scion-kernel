#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 88-appstore.sh ROOT [undo] : HakiOS App Store, Mescal/PAT, FairPlay MIG, Activation dylibs + scion-fairplayd + on-device sapd.
#   ENABLE_APPSTORE=0    off.   undo: all dylibs, scion-fairplayd, sapd binary/cache, and LaunchDaemons removed.
#   SAPD_DIR=DIR         optional prebuilt sapd directory (sapd-ios + sap-cache/apple-assets-v2). If unset and
#                        go+cmake+ninja are available, sapd is auto-built once into build/cache/sapd.
#   APPSTORE_SKIP_SAPD=1 skip auto-building sapd (offline smoke builds).
#   STORE_PAGES=1       our own pages in the App Store app, made from the source lists the owner adds (ios-hyper's
#                        storepages; nothing of Apple's catalogue, nothing decrypted): writes HAKIOS_STORE_PAGES=1 to
#                        /var/hakios-store.conf. Off by default: the pages cover Apple's own, should those load.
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
	/usr/lib/libscion_storepages.dylib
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

	# The pages' switch: one line of the store library's conf, put in or taken out; the file's other lines are kept.
	local conf="$R/private/var/hakios-store.conf"
	if [[ -f $conf ]]; then
		grep -v '^HAKIOS_STORE_PAGES=' "$conf" > "$conf.new" || true
		mv "$conf.new" "$conf"
		[[ -s $conf ]] || rm -f "$conf"
	fi
	if [[ ${STORE_PAGES:-0} == 1 ]]; then
		install -d -m 0755 "$R/private/var"
		echo 'HAKIOS_STORE_PAGES=1' >> "$conf"
		feature_say "STORE_PAGES=1: the App Store app shows our pages from source lists (HAKIOS_STORE_PAGES=1 in /var/hakios-store.conf)"
	fi
	/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_SK/tools/ios27/appstore/org.scion.fairplayd.plist" | sed "s/^/$FEATURE: /"

	local sapd_src=${SAPD_DIR:-}
	# The stamp of the sapd this tree's source makes (build-ios.sh writes the same value as .sapd-stamp beside sapd-ios).
	local sapd_stamp=""
	sapd_stamp=$(cat \
		"$FEATURE_SK/tools/ios27/appstore/sapd/main.go" \
		"$FEATURE_SK/tools/ios27/appstore/sapd/build-ios.sh" \
		"$FEATURE_SK/tools/ios27/apple-services/apple-roots.pem" \
		| (command -v sha256sum >/dev/null 2>&1 && sha256sum || shasum -a 256) | awk '{print $1}')
	# A SAPD_DIR of your own is taken as it is, but never silently when it was not built from this source: on 20 Dec 2026
	# a SAPD_DIR built before #925 and #926 went onto phone 1 twice, and neither fix was on the phone. STRICT=1 stops;
	# SAPD_ALLOW_STALE=1 takes it anyway.
	if [[ -n $sapd_src && -f $sapd_src/sapd-ios ]]; then
		if [[ ! -f $sapd_src/.sapd-stamp || "$(cat "$sapd_src/.sapd-stamp")" != "$sapd_stamp" ]]; then
			feature_say "WARNING: $sapd_src/sapd-ios was NOT built from this tree's sapd source (its .sapd-stamp is missing or differs): rebuild it with tools/ios27/appstore/sapd/build-ios.sh (needs go, cmake, ninja), or SAPD_ALLOW_STALE=1"
			if [[ ${STRICT:-0} == 1 && ${SAPD_ALLOW_STALE:-0} != 1 ]]; then
				echo "$FEATURE: ERROR: stale sapd in SAPD_DIR under STRICT=1" >&2
				exit 1
			fi
		fi
	fi
	if [[ -z $sapd_src && ${APPSTORE_SKIP_SAPD:-0} != 1 ]]; then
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
		else
			feature_say "WARNING: no sapd on this root: none is cached for this source and go, cmake or ninja is missing here. The App Store cannot sign without it: build it where they are (tools/ios27/appstore/sapd/build-ios.sh DIR) and pass SAPD_DIR=DIR"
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
	if [[ -f $R/private/var/hakios-store.conf ]]; then
		grep -v '^HAKIOS_STORE_PAGES=' "$R/private/var/hakios-store.conf" > "$R/private/var/hakios-store.conf.new" || true
		mv "$R/private/var/hakios-store.conf.new" "$R/private/var/hakios-store.conf"
		[[ -s $R/private/var/hakios-store.conf ]] || rm -f "$R/private/var/hakios-store.conf"
	fi
	rm -rf "$R$SAPD_DST"
	feature_say "undone: App Store dylibs, scion-fairplayd, and sapd removed"
}

feature_main "$@"
