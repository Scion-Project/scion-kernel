#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 97-hevc-enc.sh ROOT [undo] : a software HEVC ('hvc1') encoder for iOS 27's VideoToolbox, so that HEIC pictures can be
# written on the S9 and the Pixel 10 (docs/ios27/HEVC-ENCODE.md): without one, every HEIC write fails ("no encoder", -12782 from CMPhoto):
# PosterBoard's wallpaper snapshots (black backgrounds in the wallpaper previews), chronod's widget icons. The encoder is
# kvazaar (BSD-3-Clause, fetched at a pinned commit) behind tools/ios27/hevcenc/hevcenc27.c, built here with the builder's
# Xcode (tools/ios27/hevcenc/build.sh) as /usr/lib/hevcenc27.dylib and recorded for insertion into videocodecd (where iOS
# 27's VideoToolbox runs encoders for its clients). It registers as software, under its own ID, never as Apple's encoder.
# Two switches, both ON by default since the enable sweep of 18 Dec (merge-first; the phone test follows on the main image):
#   ENABLE_HEVC_ENC=0  leaves the step out (the library and the probe are not put on the root).
#   hevcenc=1          on the boot image's command line: without it the library registers nothing (one console line).
#                      NOT on the S9's default line yet: that line is at XNU's 607-byte limit (18 Dec); the default moves
#                      into hevcenc27.c (absent = on) in a follow-up.
#   HEVC_ENC_PROGRAMS  the programs the library is inserted into (default: videocodecd). The phone test may add the
#                      writers themselves ("videocodecd PosterBoard chronod heicprobe") if VideoToolbox turns out to encode
#                      in the writer's own process.
# Also the phone test's probe: /usr/local/bin/heicprobe and its launchd job /usr/local/share/scion/heicprobe.plist (not in
# LaunchDaemons: it runs only when bootstrapped by hand), and kvazaar's licence at /usr/local/share/scion/licenses/kvazaar.txt. undo: the library, its record, the probe and its job taken off.
# Idempotent.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 97-hevc-enc HEVC_ENC
ARCH=${SCION_ARCH:-arm64}	# the Pixel 10: arm64e, and signed for 16 KB pages (build-full-root.sh sets both)
LIB=/usr/lib/hevcenc27.dylib
PROBE=/usr/local/bin/heicprobe
JOB=/usr/local/share/scion/heicprobe.plist
NOTICE=/usr/local/share/scion/licenses/kvazaar.txt

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
	command -v cmake > /dev/null || feature_skip "no cmake (kvazaar is built with it)"
}

feature_apply() {
	feature_build env SCION_ARCH="$ARCH" SCION_PAGE_SIZE="${SCION_PAGE_SIZE:-}" sh "$FEATURE_SK/tools/ios27/hevcenc/build.sh" "$FEATURE_OUT" >/dev/null
	for f in hevcenc27.dylib heicprobe; do
		[[ $(lipo -archs "$FEATURE_OUT/$f") == "$ARCH" ]] || feature_die "$f is not $ARCH alone"
	done
	feature_put "$FEATURE_OUT/hevcenc27.dylib" "$R$LIB" 0755
	feature_put "$FEATURE_OUT/heicprobe" "$R$PROBE" 0755
	feature_put "$FEATURE_SK/tools/ios27/hevcenc/heicprobe.plist" "$R$JOB" 0644
	feature_put "$FEATURE_OUT/LICENSE.kvazaar" "$R$NOTICE" 0644   # BSD-3-Clause: the notice goes with the binary
	local programs=${HEVC_ENC_PROGRAMS:-videocodecd}
	feature_inject "$LIB" $programs
	feature_say "$LIB built from tools/ios27/hevcenc/ and kvazaar (sha256 $(shasum -a 256 "$R$LIB" | cut -c1-16)), to be inserted into: $programs; it registers only with hevcenc=1 on the boot image's line"
}

feature_undo() {
	feature_uninject "$LIB"
	rm -f "$R$LIB" "$R$PROBE" "$R$JOB" "$R$NOTICE"
	rmdir "$R/usr/local/share/scion/licenses" "$R/usr/local/share/scion" "$R/usr/local/share" 2>/dev/null || true
}

# on by default; ENABLE_HEVC_ENC=0 leaves it out
if [[ ${2:-apply} == apply && ${ENABLE_HEVC_ENC:-1} != 1 ]]; then
	echo "97-hevc-enc: off (ENABLE_HEVC_ENC=0)"
	exit 0
fi
feature_main "$@"
