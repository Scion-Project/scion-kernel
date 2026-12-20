#!/bin/bash
# SPDX-License-Identifier: MIT-0
# root-warmth.sh ROOT : does a root (a mounted volume, or its root.img on macOS) carry what iOS makes at its first boot?
#
# A root built from the OS images has never booted: no data containers, no LaunchServices database, empty caches. iOS
# makes them all at the first boot, and on the Galaxy S9 that is most of what "slow after an install" is (20 Dec 2026,
# docs/ios27/SPEED.md "The first boot of a root"): SpringBoard waits about 70 s for lsd to build the LaunchServices
# database, and then every wallpaper and widget extension runs once, with all eight cores busy for 16 to 22 minutes.
# A root that has booted and settled keeps all of it. gate/channel/mkroot.sh clones its channel roots from a base image,
# so a base that is cold makes every install a first boot.
#
# Prints one line per item and "root-warmth: warm" or "root-warmth: cold (...)". Reads only; an image is attached
# read-only and detached again. Exit 0 warm, 3 cold, 1 on an error.
set -u
R=${1:?usage: root-warmth.sh ROOT-DIRECTORY|ROOT.img}
M=
if [ -f "$R" ]; then
	M=$(mktemp -d) || exit 1
	hdiutil attach -readonly -owners off -nobrowse -imagekey diskimage-class=CRawDiskImage -mountpoint "$M" "$R" >/dev/null 2>&1 ||
		{ echo "root-warmth: cannot attach $R" >&2; rmdir "$M"; exit 1; }
	trap 'hdiutil detach "$M" >/dev/null 2>&1; rmdir "$M" 2>/dev/null' EXIT
	R=$M
fi
[ -d "$R/private/var" ] || { echo "root-warmth: $R has no /private/var" >&2; exit 1; }
C=$R/private/var/mobile/Containers/Data
count() { [ -d "$1" ] && find "$1" -mindepth 1 -maxdepth 1 2>/dev/null | wc -l | tr -d ' ' || echo 0; }
ls_db=$(find "$C/InternalDaemon" -maxdepth 4 -name 'com.apple.LaunchServices-*.csstore' 2>/dev/null | wc -l | tr -d ' ')
apps=$(count "$C/Application"); plugins=$(count "$C/PluginKitPlugin"); daemons=$(count "$C/InternalDaemon")
caches=$(du -sk "$R/private/var/mobile/Library/Caches" 2>/dev/null | cut -f1)
echo "LaunchServices database: $ls_db"
echo "data containers: $apps application, $plugins extension, $daemons daemon"
echo "/private/var/mobile/Library/Caches: ${caches:-0} KiB"
if [ "$ls_db" -gt 0 ] && [ "$plugins" -gt 0 ]; then echo "root-warmth: warm"; exit 0; fi
echo "root-warmth: cold (no LaunchServices database or no extension containers: every install of it is a first boot)"
exit 3
