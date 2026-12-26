#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 95-video.sh ROOT [undo] : what iOS 27 needs on the root to decode H.264 and HEVC with the S9's video codec block (docs/ios27/VIDEO.md):
# the decoder library (tools/ios27/video/mfc27.c), built here with the builder's Xcode (tools/ios27/video/build.sh) as
# /usr/lib/mfc27.dylib and recorded for insertion into videocodecd (the record next to the image; make-boot-image.sh then
# adds ";/usr/lib/mfc27.dylib,videocodecd" to sweetinject=), and the phone test's tool as /usr/local/bin/mfc27test.
# This is the ONE switch of hardware video: the kernel's side follows it. A boot image made from this root's record has
# the library on its sweetinject=, and the kernel (hakios_mfc_wanted() of the fork) switches the video codec block's
# driver on exactly when the line inserts this library: /dev/hakios-mfc, the frames' pool and memory below 4 GB come
# with it, and no boot-line argument has to agree with the root. (mfc=0 on a line turns the kernel's side off for that
# boot, and the library then registers nothing; mfc=1 turns it on without the library, for the test tool alone. A
# kernel from before 20 Dec 2026 needs lowmem=1 mfc=5 on the line instead.)
#   ENABLE_VIDEO_MFC=1 on; OFF by default: the copied frames have not run on a phone of ours (docs/ios27/VIDEO.md).
#   undo: the library, its record and the tools taken off the root.
# Idempotent. The library, the tools and the one switch ran on phone 2 on 20 Dec 2026 (H.264 and HEVC); this step itself (a root built with it) has not.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 95-video VIDEO_MFC
LIB=/usr/lib/mfc27.dylib
TOOL=/usr/local/bin/mfc27test
[[ ${2:-} == undo || ${ENABLE_VIDEO_MFC:-0} == 1 ]] || { echo "95-video: off (ENABLE_VIDEO_MFC=1 turns hardware video on, kernel and root; docs/ios27/VIDEO.md)"; exit 0; }

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
}

feature_apply() {
	feature_build sh "$FEATURE_SK/tools/ios27/video/build.sh" "$FEATURE_OUT" >/dev/null
	feature_put "$FEATURE_OUT/mfc27.dylib" "$R$LIB" 0755
	feature_put "$FEATURE_OUT/mfc27test" "$R$TOOL" 0755
	feature_put "$FEATURE_OUT/avfprobe" "$R/usr/local/bin/avfprobe" 0755
	feature_inject "$LIB" videocodecd
	feature_say "$LIB built from tools/ios27/video/mfc27.c (sha256 $(shasum -a 256 "$R$LIB" | cut -c1-16)), to be inserted into videocodecd; $TOOL with it; a boot image made with this root's record switches the kernel's decoder on"
}

feature_undo() {
	feature_uninject "$LIB"
	rm -f "$R$LIB" "$R$TOOL" "$R/usr/local/bin/avfprobe"
	feature_say "undone: $LIB, its record, $TOOL and avfprobe taken off the root"
}

feature_main "$@"
