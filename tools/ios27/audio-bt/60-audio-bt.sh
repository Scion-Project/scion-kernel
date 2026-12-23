#!/bin/bash
# 60-audio-bt.sh ROOT [undo] : the Galaxy S9's audio and Bluetooth on an iOS 27 root (Scion, private). By hand it is OFF unless
# AUDIO_BT=1; the root build's step fullroot/steps.d/92-audio-bt.sh runs it by default. Idempotent. Needs the kernel's abox=8
# (+ max98512, abox_rmem=1 or extra_ram) for sound and bt=7 for Bluetooth (all on by default since 17 November 2026); without
# them the plug-in finds no /dev/hakios-audio and bluetoothd no UART.
#   AUDIO_BT=1            do it
#   OS_MNT=<dir>          the IPSW's OS image mounted (System/Library/Audio and the jobs, if the root lacks them)
#   HCD=<file or dir>     Broadcom's patch for the BCM4361's Bluetooth, bcm4361B2_semco.hcd or _murata (both test phones:
#                         semco), installed as /private/var/hakios/bt/<its name> for bt=6; or a directory: every patch HCD_SUMS
#                         names, all of them required (the root build gives devices/starlte/firmware/bt: both, and the kernel
#                         takes the module's, read from the chip's OTP). Checked against HCD_SUMS (default
#                         devices/starlte/firmware/bt/SHA256SUMS, when this checkout has it) by name and sha256
#   FILES=<dir>           what build.sh made (default build/ios27-audio-bt/files of this checkout)
#   BT_NO_SCAN_CORE=0     leave out bluetoothd's own overrides (default: set, bt-prefs.py): ScanCore/EnableScanCore=NO and
#                         LowPowerCoreScan/DisableLowPowerCoreScan=YES in com.apple.MobileBluetooth.debug of /Library/Preferences
#                         and of mobile's preferences. bluetoothd takes the S9's BCM4361 for a controller with Apple's scan core
#                         and LP core; at a scan's start it asks the LP core's statistics (0xFE3B), which this chip refuses,
#                         and restarts (reason 701) every 30 s. With the overrides it stays up (phone 1, 17 November)
#   BT_ONLY=1             Bluetooth without the S9's sound (the Pixel 10, steps.d/92-bt.sh): no HakiosAudio.driver, no patch (its
#                         kernel reads the phone's own), and audiomxd and System/Library/Audio left as they are, unless
#   BT_SOUND=1            ... with it: audiomxd's job and System/Library/Audio too, for sound to headphones, which
#                         audiomxd's BTAudioHALPlugin gives to bluetoothd
#   undo                  everything this step put on the root taken off, the three launchd jobs back where they were
#                         (edit-launchd-audio-bt.py keeps that in /usr/local/share/scion/audio-bt-jobs.plist), BlueTool's
#                         scripts the root had before put back (kept as NAME.scion-orig)
set -euo pipefail
R=$1; H=$(cd "$(dirname "$0")" && pwd); SK=$(cd "$H/../../.." && pwd); F=${FILES:-$SK/build/ios27-audio-bt/files}
[[ -d $R/System/Library ]] || { echo "60-audio-bt: $R is not an iOS root" >&2; exit 1; }
A=$R/System/Library/Audio; E=$R/private/etc/bluetool; B=$R/private/var/hakios/bt
if [[ ${2:-} == undo ]]; then
	/usr/bin/python3 "$H/edit-launchd-audio-bt.py" "$R" --undo
	[[ ${BT_ONLY:-0} == 1 ]] || rm -rf "$A/Plug-Ins/HAL/HakiosAudio.driver"
	rm -f "$R/usr/libexec/hakios-inject" "$R/usr/lib/hakios.bluetool.dylib" "$R/usr/lib/hakios.bluetoothd.dylib"
	for s in "$H"/bluetool/*.script; do
		n=$(basename "$s")
		if [[ -f $E/$n.scion-orig ]]; then mv -f "$E/$n.scion-orig" "$E/$n"; else rm -f "$E/$n"; fi
	done
	rm -f "$E/.scion-new"; rmdir "$E" 2>/dev/null || true
	if [[ -f $B/.scion-files ]]; then
		while IFS= read -r f; do
			[[ -n $f && $f != */* ]] || continue
			rm -f "$B/$f"; [[ ! -f $B/.scion-orig/$f ]] || mv -f "$B/.scion-orig/$f" "$B/$f"
		done < "$B/.scion-files"
		rm -f "$B/.scion-files"; rmdir "$B/.scion-orig" 2>/dev/null || true
	fi
	rmdir "$B" 2>/dev/null && { rmdir "$R/private/var/hakios" 2>/dev/null || true; }
	/usr/bin/python3 "$H/bt-prefs.py" "$R" --undo
	[[ ! -f $A/.scion-from-ipsw ]] || rm -rf "$A"
	echo "60-audio-bt: undone"
	exit 0
fi
[[ ${AUDIO_BT:-0} == 1 ]] || { echo "60-audio-bt: AUDIO_BT not set: nothing done"; exit 0; }
ONLY=${BT_ONLY:-0}; SOUND=1; [[ $ONLY == 0 ]] || SOUND=${BT_SOUND:-0}
for f in $([[ $ONLY == 1 ]] || echo HakiosAudio.driver/HakiosAudio) hakios-inject hakios.bluetool.dylib hakios.bluetoothd.dylib; do
	[[ -f $F/$f ]] || { echo "60-audio-bt: no $F/$f (tools/ios27/audio-bt/build.sh)" >&2; exit 1; }
done
HCDS=()
if [[ -n ${HCD:-} ]]; then
	SUMS=${HCD_SUMS:-$SK/devices/starlte/firmware/bt/SHA256SUMS}
	if [[ -d $HCD ]]; then
		[[ -f $SUMS ]] || { echo "60-audio-bt: HCD=$HCD is a directory: HCD_SUMS must name its patches" >&2; exit 1; }
		for n in $(awk '$1 !~ /^#/ && NF >= 2 { sub(/^\*/, "", $2); print $2 }' "$SUMS"); do HCDS+=("$HCD/$n"); done
		[[ ${#HCDS[@]} -gt 0 ]] || { echo "60-audio-bt: $SUMS names no patch" >&2; exit 1; }
	else
		HCDS=("$HCD")
	fi
	for h in "${HCDS[@]}"; do
		[[ -f $h ]] || { echo "60-audio-bt: no $h" >&2; exit 1; }
		[[ ! -f $SUMS ]] || grep -q "^$(shasum -a 256 "$h" | cut -c1-64)  \*\{0,1\}$(basename "$h")\$" "$SUMS" ||
			{ echo "60-audio-bt: $h is not one of the patches $SUMS names (by name and sha256)" >&2; exit 1; }
	done
fi
# (fullroot/steps.d/93-bt-hal-plugin.sh renames it while bluetoothd is off, and it is on now)
b=$A/Plug-Ins/HAL/BTAudioHALPlugin.driver; if [[ ! -d $b && -d $b.disabled ]]; then mv "$b.disabled" "$b"; fi
if [[ $SOUND == 1 && ! -d $A/Plug-Ins/HAL/BTAudioHALPlugin.driver ]]; then
	[[ -n ${OS_MNT:-} && -d $OS_MNT/System/Library/Audio ]] || { echo "60-audio-bt: $A missing and no OS_MNT" >&2; exit 1; }
	[[ -d $A ]] || { mkdir -p "$A"; : > "$A/.scion-from-ipsw"; }
	/usr/bin/rsync -aH "$OS_MNT/System/Library/Audio/" "$A/"
	echo "60-audio-bt: System/Library/Audio from the IPSW ($(du -sh "$A" | cut -f1))"
fi
if [[ $ONLY == 0 ]]; then rm -rf "$A/Plug-Ins/HAL/HakiosAudio.driver"; cp -R "$F/HakiosAudio.driver" "$A/Plug-Ins/HAL/"; fi
install -m 755 "$F/hakios-inject" "$R/usr/libexec/hakios-inject"
install -m 755 "$F/hakios.bluetool.dylib" "$F/hakios.bluetoothd.dylib" "$R/usr/lib/"
mkdir -p "$E"
for s in "$F"/bluetool/*.script; do
	n=$(basename "$s")
	# the root's own script of that name kept once (BlueTool's .scion-new lists the names this step added)
	if [[ ! -f $E/$n ]]; then
		echo "$n" >> "$E/.scion-new"
	elif [[ ! -f $E/$n.scion-orig ]] && ! grep -qx "$n" "$E/.scion-new" 2>/dev/null; then
		cp -p "$E/$n" "$E/$n.scion-orig"
	fi
	install -m 644 "$s" "$E/$n"
done
if [[ ${#HCDS[@]} -gt 0 ]]; then
	mkdir -p "$B"; touch "$B/.scion-files"
	for src in "${HCDS[@]}"; do
		h=$(basename "$src")
		if ! grep -qx "$h" "$B/.scion-files"; then
			# the root's own patch of that name: left alone when it is the same, else kept for undo
			if [[ -f $B/$h ]] && ! cmp -s "$src" "$B/$h"; then mkdir -p "$B/.scion-orig"; cp -p "$B/$h" "$B/.scion-orig/$h"; fi
			[[ -f $B/$h ]] || echo "$h" >> "$B/.scion-files"
			[[ ! -f $B/.scion-orig/$h ]] || echo "$h" >> "$B/.scion-files"
		fi
		cmp -s "$src" "$B/$h" || install -m 644 "$src" "$B/$h"
	done
	echo "60-audio-bt: $(for src in "${HCDS[@]}"; do basename "$src"; done | tr '\n' ' ')in /private/var/hakios/bt"
elif [[ $ONLY == 0 ]]; then
	echo "60-audio-bt: no HCD given: bt=6 will find no patch (put the phone's own .hcd in /private/var/hakios/bt/)"
fi
[[ ${BT_NO_SCAN_CORE:-1} == 0 ]] || /usr/bin/python3 "$H/bt-prefs.py" "$R"
[[ ${AUDIO_BT_LOG:-0} == 1 ]] && { mkdir -p "$R/private/var/local/oslog"; chmod 777 "$R/private/var/local/oslog"; }
/usr/bin/python3 "$H/edit-launchd-audio-bt.py" "$R" ${OS_MNT:+"$OS_MNT/System/Library/xpc/launchd.plist"} $([[ $SOUND == 1 ]] || echo --no-sound)
echo "60-audio-bt: done"
