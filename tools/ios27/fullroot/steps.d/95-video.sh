#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 95-video.sh ROOT [undo] : what iOS 27 needs on the root to decode H.264 with the S9's video codec block (docs/ios27/VIDEO.md):
# the decoder library (tools/ios27/video/mfc27.c), built here with the builder's Xcode (tools/ios27/video/build.sh) as
# /usr/lib/mfc27.dylib and recorded for insertion into videocodecd (the record next to the image; make-boot-image.sh then
# adds ";/usr/lib/mfc27.dylib,videocodecd" to sweetinject=), and the phone test's tool as /usr/local/bin/mfc27test.
# The kernel's side is NOT on by default either: /dev/hakios-mfc needs mfc=5 on the boot image's command line. Without it
# the library registers nothing in videocodecd and video is decoded in software, as before.
#   ENABLE_VIDEO_MFC=1 on; OFF by default until a phone has run it (build-full-root.sh runs every step).
#   undo: the library, its record and the tool taken off the root.
# Idempotent. NOT run on a phone: neither the library nor this step.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 95-video VIDEO_MFC
LIB=/usr/lib/mfc27.dylib
TOOL=/usr/local/bin/mfc27test
[[ ${2:-} == undo || ${ENABLE_VIDEO_MFC:-0} == 1 ]] || { echo "95-video: off (ENABLE_VIDEO_MFC=1 turns it on; not yet run on a phone)"; exit 0; }

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build sh "$FEATURE_SK/tools/ios27/video/build.sh" "$FEATURE_OUT" >/dev/null
	feature_put "$FEATURE_OUT/mfc27.dylib" "$R$LIB" 0755
	feature_put "$FEATURE_OUT/mfc27test" "$R$TOOL" 0755
	feature_put "$FEATURE_OUT/avfprobe" "$R/usr/local/bin/avfprobe" 0755
	feature_inject "$LIB" videocodecd
	feature_say "$LIB built from tools/ios27/video/mfc27.c (sha256 $(shasum -a 256 "$R$LIB" | cut -c1-16)), to be inserted into videocodecd; $TOOL with it; the kernel's decoder needs mfc=5 on the boot image's line"
}

feature_undo() {
	feature_uninject "$LIB"
	rm -f "$R$LIB" "$R$TOOL"
	feature_say "undone: $LIB, its record and $TOOL taken off the root"
}

feature_main "$@"
