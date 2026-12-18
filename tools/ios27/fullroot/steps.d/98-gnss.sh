#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 98-gnss.sh ROOT [undo] : the S9's GNSS receiver (the BCM4775 behind the sensor hub, docs/gnss.md) ready on the root, in
# /private/var/hakios/gnss:
#   gnss-esw-<N>-<ADDR>.bin  the baseband's code (ESW), cut from the vendor gpsd by scion-starlte's fetch-firmware.sh and
#                            checked against its firmware/gnss/SHA256SUMS (firmware.sh); never in a repository
#   gnssrun                  the bring-up and watch tool (tools/ios27/gnss/gnssrun.c, built here with the builder's Xcode);
#                            it reads the ESW from this directory by default and prints counts only, never a position
#   scion-gnssd              the location provider: the receiver as locationd's com.apple.gpsd (tools/ios27/gnss/scion-gnssd.c)
# The kernel's side (/dev/hakios-gnss, the hub driver) is on by default.
#   ENABLE_GNSS=0           off.   undo: the directory taken off the root, and the provider's job and preference as they were.
#   ENABLE_GNSS_PROVIDER=1  launchd's com.apple.gpsd job starts scion-gnssd instead of Apple's gpsd (which stays off), its
#                           disabled override is taken out, and locationd's UseLegacyLibXpc is set, which makes locationd
#                           use that service, and Location Services is switched on (tools/ios27/gnss/provider-root.py). Off by default until its phone test
#                           passes: without it the files wait for gnssrun, by hand.
#   GNSS_BIN_DIR=DIR        take gnssrun and scion-gnssd from DIR instead of building them (a build without Xcode, the host test)
# Idempotent. The ESW and gnssrun have been run on a phone from /private/var/tmp (18 December 2026: ESW loaded and read
# back, engine ON, GPS detections indoors); this step has NOT been run on a phone.
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 98-gnss GNSS
DIR=/private/var/hakios/gnss

feature_inputs() {
	fw_prepare || feature_die "the device's firmware is not complete (above): the build stops (ENABLE_GNSS=0 builds the root without GNSS)"
	[[ -f $FIRMWARE_DIR/gnss/SHA256SUMS ]] || feature_skip "$FIRMWARE_DIR has no gnss/SHA256SUMS (a device repository from before the ESW's sums)"
	if [[ -n ${GNSS_BIN_DIR:-} ]]; then
		[[ -f $GNSS_BIN_DIR/gnssrun && -f $GNSS_BIN_DIR/scion-gnssd ]] || feature_die "GNSS_BIN_DIR=$GNSS_BIN_DIR lacks gnssrun or scion-gnssd"
	else
		feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK for gnssrun and scion-gnssd: set DEVELOPER_DIR (or GNSS_BIN_DIR)"
	fi
}

feature_apply() {
	local bin=${GNSS_BIN_DIR:-$FEATURE_OUT} f n=0
	[[ -n ${GNSS_BIN_DIR:-} ]] || feature_build sh "$FEATURE_SK/tools/ios27/gnss/build.sh" "$FEATURE_OUT" >/dev/null
	for f in $(fw_files gnss); do
		feature_put "$FIRMWARE_DIR/gnss/$f" "$R$DIR/$f" 0644
		n=$((n + 1))
	done
	feature_put "$bin/gnssrun" "$R$DIR/gnssrun" 0755
	feature_put "$bin/scion-gnssd" "$R$DIR/scion-gnssd" 0755
	feature_say "the ESW ($n pieces, checked), gnssrun (sha256 $(fw_sha "$R$DIR/gnssrun" | cut -c1-16)) and scion-gnssd (sha256 $(fw_sha "$R$DIR/scion-gnssd" | cut -c1-16)) in $DIR"
	if [[ ${ENABLE_GNSS_PROVIDER:-0} == 1 ]]; then
		/usr/bin/python3 "$FEATURE_SK/tools/ios27/gnss/provider-root.py" "$R" | sed "s/^/$FEATURE: /"
	else
		/usr/bin/python3 "$FEATURE_SK/tools/ios27/gnss/provider-root.py" "$R" --undo > /dev/null
		feature_say "provider off (ENABLE_GNSS_PROVIDER=1 makes it locationd's com.apple.gpsd; not yet run on a phone)"
	fi
}

feature_undo() {
	/usr/bin/python3 "$FEATURE_SK/tools/ios27/gnss/provider-root.py" "$R" --undo | sed "s/^/$FEATURE: /"
	rm -rf "$R$DIR"
	rmdir "$R/private/var/hakios" 2>/dev/null || true
	feature_say "undone: $DIR taken off the root"
}

feature_main "$@"
