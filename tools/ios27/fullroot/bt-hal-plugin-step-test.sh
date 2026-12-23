#!/bin/bash
# SPDX-License-Identifier: MIT-0
# bt-hal-plugin-step-test.sh : steps.d/93-bt-hal-plugin.sh on a synthetic root (no phone, no Apple files)
set -euo pipefail
H=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
D=$T/System/Library/Audio/Plug-Ins/HAL/BTAudioHALPlugin.driver; O=$T/private/var/db/com.apple.xpc.launchd/disabled.plist
mkdir -p "$T/System/Library/xpc" "$D" "${O%/*}"; echo code > "$D/BTAudioHALPlugin"
jobs() { python3 -c 'import plistlib,sys; plistlib.dump({"LaunchDaemons": {l: {"Label": l} for l in sys.argv[2:]}}, open(sys.argv[1], "wb"))' "$T/System/Library/xpc/launchd.plist" "$@"; }
override() { python3 -c 'import plistlib,sys; plistlib.dump({"com.apple.bluetoothd": sys.argv[2] == "1"}, open(sys.argv[1], "wb"))' "$O" "$1"; }
step() { bash "$H/steps.d/93-bt-hal-plugin.sh" "$T" >/dev/null; }
in_place() { [[ $(cat "$D/BTAudioHALPlugin" 2>/dev/null) == code && ! -e $D.disabled ]] && echo "ok   $1" || { echo "FAIL $1"; exit 1; }; }
parked() { [[ $(cat "$D.disabled/BTAudioHALPlugin" 2>/dev/null) == code && ! -e $D ]] && echo "ok   $1" || { echo "FAIL $1"; exit 1; }; }
jobs com.apple.audiomxd com.apple.bluetoothd; step; in_place "bluetoothd is on: nothing changed"
jobs com.apple.audiomxd; step;                      parked "bluetoothd has no job: disabled"
step;                                               parked "again: the same"
mkdir "$D"; echo code > "$D/BTAudioHALPlugin"; step; parked "a fresh copy beside the disabled one: one is left, disabled"
jobs com.apple.audiomxd com.apple.bluetoothd; step; in_place "bluetoothd is back: put back"
override 1; step;                                   parked "launchd's own list says bluetoothd is off: disabled"
override 0; step;                                   in_place "and on again: put back"
rm -rf "$D"; jobs com.apple.audiomxd; step; [[ ! -e $D && ! -e $D.disabled ]] && echo "ok   a root without the plug-in: nothing made" || { echo "FAIL made something"; exit 1; }
rm "$T/System/Library/xpc/launchd.plist"; if step 2>/dev/null; then echo "FAIL no launchd.plist, and no word"; exit 1; fi; echo "ok   no launchd.plist: the step stops"
echo "bt-hal-plugin-step-test: all passed"
