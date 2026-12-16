#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 47-storage.sh ROOT [undo] : let launchd start com.apple.spaceattributiond, the space-attribution daemon behind
# Settings > General > iPhone Storage, on the S9.
#
# iOS 27.2.1 24B156's job (/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist) carries
# `_LimitLoadToDeviceTree` = (filesystems:e-apfs): launchd loads it only where the device tree's /filesystems node has an
# e-apfs property. The S9's ADT has none (the root is HFS+, and the boot image does not claim APFS), so launchd refuses the
# job at every boot: "Failed to bootstrap path: path = /System/Library/LaunchDaemons/com.apple.spaceattributiond.plist,
# error = 138: Service cannot be loaded on this hardware" (the owner root's launchd.log, 28-30 Nov 2026), and every client
# then gets "failed lookup: name = com.apple.spaceattributiond ... error = 3" (mobileassetd, milod, fileproviderd). On
# phone 1 iPhone Storage spins forever with Preferences at 95-97% CPU and launchd at about 55%, and storagedatad and
# storagekitd are never started (9 and 10 Dec 2026): the same signature as Settings > Wi-Fi had while wifid could not be
# loaded for the same reason (docs/ios27/WIFI.md; tools/ios27/wifi/62-wifid-loadable.sh). That this job is the cause of the
# spinner is a HYPOTHESIS until a phone shows it (docs/ios27/SETTINGS.md, "iPhone Storage").
#
# This drops the key from the job, as 62-wifid-loadable.sh does for wifid and Scion's 16.5 userland/mkjobs.py did: the
# job is Apple's, unchanged otherwise, in the launchd cache /System/Library/xpc/launchd.plist (and launchd-disabled.plist,
# should it have been moved there) and in its own plist under LaunchDaemons. Only the value filesystems:e-apfs is taken out;
# a job limited to anything else is left alone. The device tree is not changed: claiming APFS on an HFS+ root would be false.
# The values taken out are kept in /usr/local/share/scion/storage-limit.plist; undo puts them back and deletes that file.
# Default OFF (phone 1, 12 Dec 2026, notes fileindexerd-1212): on the S9's HFS+ root the loaded job does no work and loops.
# spaceattributiond checks that /private/var and /private/var/mobile report VOL_CAP_FMT_CLONE_MAPPING (full clone tracking,
# an APFS feature; sweet_hfs's clonefile is a copy and does not claim it), logs "Space Attribution Framework is NOT supported"
# and exits 0. launchd starts it again 10 s later, every 10 s for as long as the phone is up (FT2 boot: from boot +23 s, 21
# starts in 3.5 min; still looping with fileindexerd stopped, so some client's request keeps it demanded). Past that check it
# works through APFS-private fsctls ('J' group), which HFS+ answers with ENOTTY. Left limited, its clients get a lookup error
# at once instead (fileindexerd scans and finishes without it: FB1/FT1 boots). ENABLE_STORAGE_JOBS=1 turns this step on.
# Idempotent.
set -euo pipefail
R=${1:?usage: 47-storage.sh ROOT [undo]}
if [[ ${2:-} != undo ]]; then
	[[ ${ENABLE_STORAGE_JOBS:-0} == 1 ]] || { echo "47-storage: off (default; ENABLE_STORAGE_JOBS=1 turns it on)"; exit 0; }
fi
[[ -f $R/System/Library/xpc/launchd.plist ]] || { echo "47-storage: $R has no launchd.plist" >&2; exit 1; }
/usr/bin/python3 -I - "$R" "${2:-apply}" <<'PY'
import os, plistlib, sys
root, how = sys.argv[1:]
KEEP = os.path.join(root, 'usr/local/share/scion/storage-limit.plist')
kept = plistlib.load(open(KEEP, 'rb')) if os.path.exists(KEEP) else {}
LABELS = ('com.apple.spaceattributiond',)
ONLY = ['filesystems:e-apfs']
changed = 0

def write(p, d, st):
    data = plistlib.dumps(d, fmt=plistlib.FMT_BINARY); plistlib.loads(data)
    with open(p, 'r+b') as f:
        f.seek(0); f.write(data); f.truncate()
    if os.geteuid() == 0:
        os.chown(p, st.st_uid, st.st_gid)

places = ['System/Library/xpc/launchd.plist', 'System/Library/xpc/launchd-disabled.plist'] + \
         ['System/Library/LaunchDaemons/%s.plist' % l for l in LABELS]
for rel in places:
    p = os.path.join(root, rel)
    if not os.path.exists(p):
        continue
    st = os.stat(p); d = plistlib.load(open(p, 'rb')); n = 0
    jobs = {'': d} if '/LaunchDaemons/' in rel else (d.get('LaunchDaemons', d) if rel.endswith('/launchd.plist') else d)
    for k, j in jobs.items():
        if not isinstance(j, dict) or j.get('Label') not in LABELS:
            continue
        slot = rel + '|' + k
        if how == 'undo':
            if slot in kept and '_LimitLoadToDeviceTree' not in j:
                j['_LimitLoadToDeviceTree'] = kept[slot]; n += 1
        elif j.get('_LimitLoadToDeviceTree') == ONLY:
            kept.setdefault(slot, j.pop('_LimitLoadToDeviceTree')); n += 1
        elif '_LimitLoadToDeviceTree' in j:
            print('47-storage: %s in %s is limited to %s, not %s: left alone' % (j['Label'], rel, j['_LimitLoadToDeviceTree'], ONLY))
    if n:
        write(p, d, st); changed += n
if how == 'undo':
    if os.path.exists(KEEP):
        os.remove(KEEP)
    print('47-storage: undone, com.apple.spaceattributiond limited to filesystems:e-apfs again (%d place(s) changed)' % changed)
else:
    if changed:
        os.makedirs(os.path.dirname(KEEP), exist_ok=True)
        with open(KEEP, 'wb') as f:
            plistlib.dump(kept, f, fmt=plistlib.FMT_XML)
    print('47-storage: com.apple.spaceattributiond no longer limited to an APFS device tree (%d place(s) changed)' % changed)
PY
