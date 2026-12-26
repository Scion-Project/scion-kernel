#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 98-looksmgr.sh ROOT [undo] : looksmgr, danstronics' small app for Liquid Glass, Reduce Transparency and Reduce Motion on one page
# (tools/ios27/looksmgr/README.md), as a built-in application. Optional: only with
#   ENABLE_LOOKSMGR=1
# NOT run on a phone by us.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
export ENABLE_LOOKSMGR=${ENABLE_LOOKSMGR:-0}
feature_setup 98-looksmgr LOOKSMGR
A=$1/Applications/looksmgr.app
feature_inputs() { feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"; }
feature_apply() {
	feature_build env SCION_PAGE_SIZE="${SCION_PAGE_SIZE:-$([[ ${DEVICE:-starlte} == frankel ]] && echo 16384 || echo 4096)}" \
		bash "$FEATURE_SK/tools/ios27/looksmgr/build.sh" "$FEATURE_OUT"
	rm -rf "$A"; mkdir -p "$R/Applications"; cp -R "$FEATURE_OUT/looksmgr.app" "$A"
	chmod -R u=rwX,go=rX "$A"; [[ $EUID != 0 ]] || chown -R 0:0 "$A"
	feature_say "looksmgr in /Applications"
}
feature_undo() { rm -rf "$A"; feature_say "undone"; }
feature_main "$@"
