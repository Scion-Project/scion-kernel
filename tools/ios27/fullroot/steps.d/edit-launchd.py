#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""edit-launchd.py ROOT LISTS_DIR [--set bp|min] [--hogs] [--no-stopgap] [--keep LABEL,...] : launchd job edits of the full root (declarative + idempotent: the
chosen set is moved to launchd-disabled.plist and every other job that plist holds is put back; the rule is ../launchd_jobset.py's,
which speed/edit-s1.py uses too, so a job a later feature step put back, 92-audio-bt's bluetoothd, stays when this runs again).
  1. hardware list (daemons-hw.list): jobs removed from launchd.plist, kept in launchd-disabled.plist (restorable)
  2. --set min : crash-loop list (daemons-crashloop.list) [+ daemons-hogs.list with --hogs], by exact Label
     --set bp  : the default: daemons-bp.keys, the hardware-less jobs only (until 18 Nov 2026 also crash loops, the 84 speed trims and CPU hogs)
     stop-gaps (both sets, unless --no-stopgap): daemons-stopgap.list, by exact Label: jobs kept off ONLY until the cause on their line
                is fixed (each one a tracked task in docs/ios27/FULLROOT.md "Stop-gaps (tracked)")
     --keep   : jobs (exact Label, or exact job key) left in launchd.plist although 1. or 2. would move them out; empty by
                default (no change). For a test of what a removed daemon does, e.g. com.apple.siriactionsd for Control Centre's
                controls (docs/ios27/CONTROL-CENTRE.md); a keep that matches no job is said.
  3. _PanicOnCrash dropped from every job (a crash loop must never panic the kernel on this port)
  4. launchd-override list -> /private/var/db/com.apple.xpc.launchd/disabled.plist
     --gpsd-off : also com.apple.gpsd disabled there (20-launchd.sh gives it unless SCION_GPSD_JOBOFF=0 or SCION_GPSD_OFF=0). The job stays in
                launchd.plist; launchd does not start it or publish its service, so a client's lookup of com.apple.gpsd
                fails (no receiver, honestly). Without the flag a disabled-by-this-flag entry is taken out again, unless the
                override list names com.apple.gpsd itself (docs/ios27/LOCATION.md)
"""
import os, plistlib, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import launchd_jobset as js

root, lists = sys.argv[1], sys.argv[2]
hogs = '--hogs' in sys.argv
gpsd_off = '--gpsd-off' in sys.argv
stopgap = '--no-stopgap' not in sys.argv
DSET = sys.argv[sys.argv.index('--set') + 1] if '--set' in sys.argv else 'bp'
KEEP = set(x for x in (sys.argv[sys.argv.index('--keep') + 1] if '--keep' in sys.argv else '').replace(',', ' ').split() if x)
assert DSET in js.SETS, DSET
lp = root + '/System/Library/xpc/launchd.plist'; dp = root + '/System/Library/xpc/launchd-disabled.plist'
d = plistlib.load(open(lp, 'rb'))
try: dis = plistlib.load(open(dp, 'rb'))
except FileNotFoundError: dis = {}
jobs = d['LaunchDaemons']
want = js.JobSet.from_lists(lists, DSET, hogs=hogs, stopgap=stopgap, keep=KEEP)
js.settle(jobs, dis, want)
moved = [js.label(k, j) for k, j in dis.items()]
kept = [js.label(k, j) for k, j in jobs.items() if want.named(k, j) and want.kept(k, j)]
pc = js.drop_panic_on_crash(jobs)
with open(lp, 'r+b') as f:
    f.seek(0); f.write(plistlib.dumps(d, fmt=plistlib.FMT_BINARY)); f.truncate()
with open(dp, 'wb') as f:
    f.write(plistlib.dumps(dis, fmt=plistlib.FMT_BINARY))
os.chmod(dp, 0o644); os.chown(dp, 0, 0)
print(f'launchd.plist: {len(moved)} jobs moved to launchd-disabled.plist ({len(jobs)} left), _PanicOnCrash dropped from {pc}')
print('  moved:', ' '.join(sorted(moved)))
if KEEP:
    print('  kept on (--keep):', ' '.join(sorted(kept)) or '-')
    lk = {js.label(k, j) for k, j in jobs.items()} | set(jobs)
    nok = sorted(x for x in KEEP if x not in lk)
    if nok: print('  --keep names no job of this root:', ' '.join(nok))
miss = sorted(x for x in want.labels - want.keep if x not in set(moved))
if miss: print('  not on this root:', ' '.join(miss))
ov = root + '/private/var/db/com.apple.xpc.launchd/disabled.plist'
os.makedirs(os.path.dirname(ov), exist_ok=True)
try: o = plistlib.load(open(ov, 'rb'))
except FileNotFoundError: o = {}
lo = js.overrides(lists)
o.update(lo)
GPSD = 'com.apple.gpsd'
if gpsd_off:
    o[GPSD] = True
elif GPSD not in lo and o.get(GPSD) is True:
    del o[GPSD]   # declarative: a build without the flag undoes it (a False someone set by hand is left alone)
open(ov, 'wb').write(plistlib.dumps(o, fmt=plistlib.FMT_BINARY)); os.chmod(ov, 0o644); os.chown(ov, 0, 0)
print('disabled.plist overrides:', len(o), '(com.apple.gpsd disabled: --gpsd-off)' if gpsd_off else '')
