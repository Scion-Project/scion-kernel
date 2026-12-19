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
#   GNSS_OWNERS_LATER=1     a build without sudo (an owners-off mount): the step does not stop when what it installed is not
#                           root's; it prints the tools/ios27/s9/hfs-own.py commands that make it so on the image, offline
# Every file it installs for root (the directory, the ESW, the programs, the root preference and the job's record) must be
# root:wheel and not group- or world-writable: launchd runs scion-gnssd as root, and a root program mobile (uid 501, what a
# build without sudo writes) can change is a way to root. The step stops if one is not, after writing (fix, or undo).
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
	gnss_owners
}

# gnss_owners : every file the step installed for root is root:wheel and not group- or world-writable, or the step stops
gnss_owners() {
	local p st m bad=() dirs=() files=()
	for p in "$R$DIR" "$R$DIR"/*; do [[ -e $p && $p != *.log ]] || continue; [[ -d $p ]] && dirs+=("${p#"$R"}") || files+=("${p#"$R"}"); done
	for p in /private/var/preferences/com.apple.locationd.plist /usr/local/share/scion/gnss-job.plist; do
		[[ -e $R$p ]] && files+=("$p")
	done
	for p in "${dirs[@]}" "${files[@]}"; do
		st=$(stat -c '%u:%g:%a' "$R$p" 2>/dev/null || stat -f '%u:%g:%Lp' "$R$p")
		m=$((8#${st##*:}))
		[[ ${st%:*} == 0:0 ]] && ! ((m & 8#022)) || bad+=("$p ($st)")
	done
	((${#bad[@]})) || { feature_say "owners: ${#dirs[@]} directories and ${#files[@]} files root:wheel, none writable by others"; return 0; }
	local fix="hfs-own.py IMG --set 0:0:755 ${dirs[*]} $DIR/gnssrun $DIR/scion-gnssd; hfs-own.py IMG --set 0:0:644 $(printf '%s ' "${files[@]}" | sed "s#$DIR/gnssrun ##; s#$DIR/scion-gnssd ##")"
	if [[ ${GNSS_OWNERS_LATER:-0} == 1 ]]; then
		feature_say "NOT root's yet (${#bad[@]}): ${bad[*]}; on the unmounted image: $fix; then hfs-own.py IMG --check-root (the same paths)"
	else
		feature_die "NOT root's (${#bad[@]}): ${bad[*]}: launchd would refuse or run a program mobile can change. Run under sudo (apply-step.sh), or GNSS_OWNERS_LATER=1 and on the unmounted image: $fix"
	fi
}

feature_undo() {
	/usr/bin/python3 "$FEATURE_SK/tools/ios27/gnss/provider-root.py" "$R" --undo | sed "s/^/$FEATURE: /"
	rm -rf "$R$DIR"
	rmdir "$R/private/var/hakios" 2>/dev/null || true
	feature_say "undone: $DIR taken off the root"
}

feature_main "$@"
