#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 93-bt-hal-plugin.sh ROOT : audiomxd's Bluetooth plug-in only where bluetoothd runs. BTAudioHALPlugin.driver asks launchd for
# bluetoothd's com.apple.BTAudioHALPlugin.xpc and, when nobody offers it, asks again at once, without a pause and without end:
# on the Pixel 10's root, whose bluetoothd is off (20-launchd.sh; 92-bt.sh only with ENABLE_BT=1), audiomxd wrote 83 % of the
# system's log that way, up to 66000 lines a minute (QEMU, docs/ios27/PIXEL10.md). So without an enabled com.apple.bluetoothd
# the plug-in is renamed to .driver.disabled, as 50-xpc-disable.sh does with services, and with one it is put back. Sound by the
# phone's own driver does not use it. After 92-*, which decide about bluetoothd; every device; safe to run again.
set -euo pipefail
R=$1; P=$R/System/Library/Audio/Plug-Ins/HAL/BTAudioHALPlugin.driver
on=$(/usr/bin/env python3 -I - "$R" <<'PY'
import os, plistlib, sys
r = sys.argv[1]; name = 'com.apple.bluetoothd'
def load(p): return plistlib.load(open(r + p, 'rb')) if os.path.exists(r + p) else {}
jobs = plistlib.load(open(r + '/System/Library/xpc/launchd.plist', 'rb'))['LaunchDaemons'].values()
off = load('/private/var/db/com.apple.xpc.launchd/disabled.plist').get(name) is True
print(int(any(j.get('Label') == name and not j.get('Disabled') for j in jobs) and not off))
PY
)
if [[ $on == 1 ]]; then
	if [[ -d $P ]]; then rm -rf "$P.disabled"; elif [[ -d $P.disabled ]]; then mv "$P.disabled" "$P"; fi
	echo "93-bt-hal-plugin: bluetoothd is on: BTAudioHALPlugin.driver $([[ -d $P ]] && echo in place || echo absent)"
else
	if [[ -d $P ]]; then rm -rf "$P.disabled"; mv "$P" "$P.disabled"; fi
	echo "93-bt-hal-plugin: bluetoothd is off: BTAudioHALPlugin.driver $([[ -d $P.disabled ]] && echo disabled || echo absent)"
fi
