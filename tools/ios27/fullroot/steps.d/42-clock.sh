#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 42-clock.sh ROOT [undo] : the calendar's floor (tools/ios27/clock: scion-clockd, org.scion.clockd).
#   The S9's hardware clock was never set, so a boot starts at sweetepoch=, the moment the BOOT image was made (ten days
#   behind on 20 Dec 2026), until timed hears from the network. This step writes the time the root is built into
#   /usr/local/share/scion/clock-build and installs scion-clockd, which at boot raises the clock (never lowers it) to the
#   newer of that and the last time it saved on the phone (/private/var/db/scion-clock/last), and says so on the console.
#   ENABLE_CLOCK_FLOOR=0  off.   CLOCK_STAMP=SECONDS  the build time to write (default: now).
#   undo: the program, the stamp, the LaunchDaemon and the saved time removed.
#   Used by the full root build and by gate/channel/mkroot.sh (a channel root).
set -euo pipefail
. "$(cd "$(dirname "$0")/.." && pwd)/feature.sh"
feature_setup 42-clock CLOCK_FLOOR

BIN=/usr/libexec/scion-clockd
STAMP=/usr/local/share/scion/clock-build
SAVE=/private/var/db/scion-clock
DAEMON_HELPER="$FEATURE_SK/tools/ios27/apple-services/launchd-daemon.py"

feature_inputs() {
	feature_have_sdk || feature_skip "no Xcode with the iPhoneOS SDK: set DEVELOPER_DIR"
	[[ ${CLOCK_STAMP:-1} =~ ^[0-9]+$ ]] || feature_die "CLOCK_STAMP=${CLOCK_STAMP}: seconds since 1970"
}

feature_apply() {
	local now=${CLOCK_STAMP:-$(date +%s)}
	feature_build bash "$FEATURE_SK/tools/ios27/clock/build.sh" "$FEATURE_OUT" --pagesize "${SCION_PAGE_SIZE:-4096}" >/dev/null
	feature_put "$FEATURE_OUT/bin/scion-clockd" "$R$BIN" 0755
	printf '%s\n' "$now" > "$FEATURE_OUT/clock-build"
	feature_put "$FEATURE_OUT/clock-build" "$R$STAMP" 0644
	install -d -m 0755 "$R$SAVE"
	rm -f "$R$SAVE/last" "$R$SAVE/last.new"         # a root just built knows no later time than its stamp
	[[ $EUID != 0 ]] || chown 0:0 "$R$SAVE" "$(dirname "$R$STAMP")"
	/usr/bin/python3 "$DAEMON_HELPER" "$R" "$FEATURE_OUT/daemons/org.scion.clockd.plist" | sed "s/^/$FEATURE: /"
	feature_say "$BIN installed; the root's build time is $now ($(date -u -r "$now" '+%Y-%m-%d %H:%M:%S UTC' 2>/dev/null || date -u -d "@$now" '+%Y-%m-%d %H:%M:%S UTC'))"
}

feature_undo() {
	/usr/bin/python3 "$DAEMON_HELPER" "$R" org.scion.clockd --undo | sed "s/^/$FEATURE: /"
	rm -f "$R$BIN" "$R$STAMP" "$R$SAVE/last" "$R$SAVE/last.new"
	rmdir "$R$SAVE" 2>/dev/null || true
	feature_say "undone: $BIN, its stamp and LaunchDaemon removed"
}

feature_main "$@"
