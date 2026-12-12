#!/usr/bin/env python3
"""edit-s1.py VOL [LIST] [--lists DIR] [--keep LABEL,...] [--dry-run] : put an existing S9 root image's launchd job set in the state the
full-root build makes (DECLARATIVE + idempotent: running it again with a shorter list puts the jobs it no longer names back on).

The disabled set is: tools/ios27/fullroot/lists/daemons-hw.list (substring of job key or Label, hardware the S9 does not have),
daemons-bp.keys (job keys), daemons-stopgap.list (exact Labels: the measured stop-gaps, each with its tracking note) and LIST
(default trim-s1.list next to this file; exact Labels), minus --keep. Every other job that VOL/System/Library/xpc/launchd-disabled.plist
holds goes back into launchd.plist (appended in the order launchd-disabled.plist has them, _PanicOnCrash dropped as the full-root step does);
jobs the set names are moved out of launchd.plist. Two cases are left exactly as they are:
  - a job key present in BOTH plists (the launchd.plist copy was put there by a later feature step),
  - a job run through /usr/libexec/hakios-inject (92-audio-bt's bluetoothd: the hardware list names Apple's, not this one).
Both plists are rewritten in place (same inode, owner, mode, binary format). It also writes the launchctl overrides of
lists/launchd-override-disabled.list into VOL/private/var/db/com.apple.xpc.launchd/disabled.plist, as the full-root step does (an image
made before 18 Nov 2026 kept rapportd disabled there, and homed's CompanionLink retries then doubled every ~2 min until it hit its
memory limit: FULLROOT.md, "Stop-gaps (tracked)"). It also takes backboardd out of
VOL/private/var/local/mtl2-clients (the Metal clients of tools/ios27/metal/install-metal27.py) when that file is there.
Until 11 Dec 2026 this script only moved jobs out, so an image trimmed with an older, longer list stayed trimmed (PR 579's risk note).
"""
import os, plistlib, sys

H = os.path.dirname(os.path.abspath(__file__))
args = [a for a in sys.argv[1:]]
def opt(name, default=None):
    if name in args:
        i = args.index(name); v = args[i + 1]; del args[i:i + 2]; return v
    return default
LISTS = opt('--lists', os.path.join(H, '..', 'fullroot', 'lists'))
KEEP = set(x for x in (opt('--keep', '') or '').replace(',', ' ').split() if x)
DRY = '--dry-run' in args
args = [a for a in args if a != '--dry-run']
if len(args) not in (1, 2):
    sys.exit(__doc__)
vol = args[0]; lst = args[1] if len(args) == 2 else os.path.join(H, 'trim-s1.list')

def rd(p):
    return [l.split('#')[0].strip() for l in open(p) if l.split('#')[0].strip()]
hw = rd(os.path.join(LISTS, 'daemons-hw.list'))
keys = set(rd(os.path.join(LISTS, 'daemons-bp.keys')))
labels = set(rd(os.path.join(LISTS, 'daemons-stopgap.list'))) | set(rd(lst))

def label(k, j):
    return (j.get('Label') if isinstance(j, dict) else None) or k
def wanted_off(k, j):
    lab = label(k, j)
    if lab in KEEP or k in KEEP:
        return False
    return any(h in k or h in lab for h in hw) or k in keys or lab in labels
def by_step(j):
    return isinstance(j, dict) and (j.get('ProgramArguments') or [None])[0] == '/usr/libexec/hakios-inject'

x = os.path.join(vol, 'System/Library/xpc')
lp = os.path.join(x, 'launchd.plist'); dp = os.path.join(x, 'launchd-disabled.plist')
lraw = open(lp, 'rb').read()
draw = open(dp, 'rb').read() if os.path.exists(dp) else None
fmt_l = plistlib.FMT_BINARY if lraw[:6] == b'bplist' else plistlib.FMT_XML
fmt_d = plistlib.FMT_BINARY if draw is None or draw[:6] == b'bplist' else plistlib.FMT_XML
d = plistlib.loads(lraw); dis = plistlib.loads(draw) if draw else {}
jobs = d['LaunchDaemons']

moved_out = [k for k, j in jobs.items() if wanted_off(k, j) and k not in dis and not by_step(j)]
restore = [k for k, j in dis.items() if not wanted_off(k, j) and k not in jobs]
for k in moved_out:
    dis[k] = jobs.pop(k)
for k in restore:
    j = dis.pop(k)
    if isinstance(j, dict):
        j.pop('_PanicOnCrash', None)
    jobs[k] = j
off_labels = {label(k, j) for k, j in dis.items()}
missing = sorted(labels - off_labels - KEEP)
print(f'edit-s1: {len(moved_out)} jobs moved out, {len(restore)} put back; now {len(jobs)} in launchd.plist, {len(dis)} in launchd-disabled.plist')
if moved_out: print('  moved out:', ' '.join(sorted(label(k, dis[k]) for k in moved_out)))
if restore: print('  put back:', ' '.join(sorted(label(k, jobs[k]) for k in restore)))
if missing: print('  named but not on this root:', ' '.join(missing))
ovp = os.path.join(vol, 'private/var/db/com.apple.xpc.launchd/disabled.plist')
oraw = open(ovp, 'rb').read() if os.path.exists(ovp) else None
ov = plistlib.loads(oraw) if oraw else {}
want = {}
for l in rd(os.path.join(LISTS, 'launchd-override-disabled.list')):
    lab, val = l.split(); want[lab] = (val == 'true')
changed = sorted(k for k, v in want.items() if ov.get(k) != v)
ov.update(want)
print('launchctl overrides:', ', '.join('%s=%s' % (k, str(want[k]).lower()) for k in changed) if changed else 'unchanged')
if DRY:
    sys.exit(0)
for p, obj, fmt, old in ((lp, d, fmt_l, lraw), (dp, dis, fmt_d, draw)):
    b = plistlib.dumps(obj, fmt=fmt)
    if b == old:
        continue
    if old is None:
        with open(p, 'wb') as f:
            f.write(b)
        os.chmod(p, 0o644)
        try: os.chown(p, 0, 0)
        except PermissionError: pass
        continue
    with open(p, 'r+b') as f:      # in place: same inode, owner, mode, flags
        f.seek(0); f.write(b); f.truncate()
if changed:
    b = plistlib.dumps(ov, fmt=plistlib.FMT_BINARY)
    if oraw is None:
        os.makedirs(os.path.dirname(ovp), exist_ok=True)
        with open(ovp, 'wb') as f:
            f.write(b)
        os.chmod(ovp, 0o644)
        try: os.chown(ovp, 0, 0)
        except PermissionError: pass
    else:
        with open(ovp, 'r+b') as f:
            f.seek(0); f.write(b); f.truncate()
mc = os.path.join(vol, 'private/var/local/mtl2-clients')
if not os.path.exists(mc):
    sys.exit(0)
s = open(mc).read().split()
if 'backboardd' in s:
    s.remove('backboardd')
    with open(mc, 'r+') as f:
        t = ' '.join(s) + '\n'; f.seek(0); f.write(t); f.truncate()
print('mtl2-clients:', open(mc).read().strip())
