#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 76-apple-compat-suites.sh ROOT [undo] : UniXNU IDS, AirDrop, and Music compatibility dylibs.
#   ENABLE_APPLE_COMPAT_SUITES=0  off.   undo: all three dylibs removed from /usr/lib.
# Loaded automatically by Scion XNU's file-gated compat injection (ids-compat=1, airdrop-compat=1,
# music-bridge=1 defaults; pass <arg>=0 to disable individually).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 76-apple-compat-suites APPLE_COMPAT_SUITES

ARCH=${SCION_ARCH:-arm64}
PAGESIZE=${SCION_PAGE_SIZE:-4096}
IDS_LIB=/usr/lib/libunixnu_ids_compat.dylib
AIRDROP_LIB=/usr/lib/libunixnu_airdrop_compat.dylib
MUSIC_LIB=/usr/lib/libunixnu_music_bridge.dylib

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_as_builder mkdir -p "$(dirname "$FEATURE_OUT")"
	feature_as_builder rm -rf "$FEATURE_OUT"
	feature_as_builder mkdir -p "$FEATURE_OUT"
	feature_as_builder /usr/bin/python3 "$FEATURE_SK/tools/ios27/apple-compat-suites/ids-compat/build.py" \
		"$FEATURE_OUT/ids" ios27 --arch "$ARCH" --pagesize "$PAGESIZE" >/dev/null
	feature_as_builder /usr/bin/python3 "$FEATURE_SK/tools/ios27/apple-compat-suites/airdrop-compat/build.py" \
		"$FEATURE_OUT/airdrop" ios27 --arch "$ARCH" --pagesize "$PAGESIZE" >/dev/null
	feature_as_builder /usr/bin/python3 "$FEATURE_SK/tools/ios27/apple-compat-suites/music-bridge/build.py" \
		"$FEATURE_OUT/music" ios27 --arch "$ARCH" --pagesize "$PAGESIZE" >/dev/null

	feature_put "$FEATURE_OUT/ids/lib/libunixnu_ids_compat.dylib" "$R$IDS_LIB" 0755
	feature_put "$FEATURE_OUT/airdrop/lib/libunixnu_airdrop_compat.dylib" "$R$AIRDROP_LIB" 0755
	feature_put "$FEATURE_OUT/music/lib/libunixnu_music_bridge.dylib" "$R$MUSIC_LIB" 0755
	feature_say "installed IDS, AirDrop, and Music compat dylibs ($ARCH, pagesize=$PAGESIZE)"
}

feature_undo() {
	rm -f "$R$IDS_LIB" "$R$AIRDROP_LIB" "$R$MUSIC_LIB"
	feature_say "undone: IDS, AirDrop, and Music compat dylibs removed"
}

feature_main "$@"
