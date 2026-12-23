#!/bin/bash
# SPDX-License-Identifier: MIT-0
# stage-root.sh OUT.img MNT TUNE BUILD : build-root.sh's first half, for a root made new: an empty HFSX volume, and on it every file of the
# OS image (MNT/os2) and of the two cryptexes (MNT/sys, MNT/app). It leaves the volume mounted at MNT/root, owners off.
set -euo pipefail
OUT=$1 M=$2 TUNE=$3 BUILD=$4; T=$M/root
mkfile -n "${SIZE_GB:-32}g" "$OUT"
D=$(hdiutil attach -nomount -nobrowse -imagekey diskimage-class=CRawDiskImage "$OUT" | awk 'NR==1 {print $1}')
newfs_hfs -s -J -b 4096 -v IOSROOT "/dev/r${D#/dev/}" >/dev/null; hdiutil detach "$D" >/dev/null
hdiutil attach -nobrowse -owners off -imagekey diskimage-class=CRawDiskImage -mountpoint "$T" "$OUT" >/dev/null
# 23: some files' owners or attributes an ordinary user cannot set; hfs-sync-owners.py puts the owners right
rs() { local rc=0; /usr/bin/rsync -aH --numeric-ids --extended-attributes "$@" || rc=$?; [[ $rc == 0 || $rc == 23 ]] || exit 1; }
rs --exclude=/.file "$M/os2/" "$T/"
C=$T/private/preboot/Cryptexes; mkdir -p "$C"/{OS,App}
rs --exclude="*.symbols" "$M/sys/" "$C/OS/"; rs "$M/app/" "$C/App/"
# the cryptexes' files under their places in /, as hard links; the OS image's own files win
mkdir -p "$T/System/Library/Caches/com.apple.dyld"
for f in "$C"/OS/System/Library/Caches/com.apple.dyld/*; do [[ ! -f $f ]] || ln "$f" "$T/System/Library/Caches/com.apple.dyld/${f##*/}"; done
for s in "$C/OS" "$C/App"; do
	while IFS= read -r -d '' f; do
		r=${f#"$s"/}; case $r in System/Library/Caches/com.apple.dyld/*) continue ;; esac
		t=$T/$r; [[ ! -e $t && ! -L $t ]] || continue
		mkdir -p "${t%/*}"; if [[ -L $f ]]; then ln -s "$(readlink "$f")" "$t"; else ln "$f" "$t"; fi
	done < <(find "$s" ! -type d -print0)
done
for b in "$M/os2/private/var/staged_system_apps"/*.app; do
	rs "$b" "$T/Applications/"; rm -rf "$T/System/Library/AppPlaceholders/${b##*/}" "$T/private/var/staged_system_apps/${b##*/}"
done
db=$T/private/var/db; mkdir -p "$db/diagnostics/timesync" "$db/uuidtext"; chmod 0751 "$db/diagnostics"
for d in diagnostics uuidtext diagnostics/timesync; do : > "$db/$d/.migrated"; done
mkdir -p "$T/private/var/keybags"; chmod 0700 "$T/private/var/keybags"
printf '%s\n' '<?xml version="1.0" encoding="UTF-8"?>' '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">' \
	'<plist version="1.0"><dict><key>KeyBagKeys</key><data>U1dFRVQ=</data></dict></plist>' > "$T/private/var/keybags/systembag.kb"
chmod 0600 "$T/private/var/keybags/systembag.kb"
[[ -f $T/sbin/launchd && -f $T/System/Library/CoreServices/SpringBoard.app/SpringBoard ]]
sed 's/|| ${EUID} != 0 //' "$TUNE" > "$M/../tune.sh"; bash "$M/../tune.sh" "$T" "$BUILD"
