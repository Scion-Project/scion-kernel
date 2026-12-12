#!/usr/bin/env python3
"""job-needs.py ROOT [--list FILE] : a job that is on has the services it needs (lists/job-needs.list).

For each line "JOB PROVIDER SERVICE": if JOB is on in ROOT, PROVIDER must be on too, must not be limited to a device tree the
S9 does not have, and must vend SERVICE. "On" = in launchd.plist and not turned off by the launchctl override file. A JOB that is
off is reported and not checked. Prints ok/info/FAIL lines like check-root.sh; exit 1 on any FAIL, 2 on a bad list or root.
Reads only; no phone, no Apple files needed beyond the root's own launchd plists."""
import os, plistlib, sys

OVERRIDES = '/private/var/db/com.apple.xpc.launchd/disabled.plist'
# device-tree limits the S9's device tree does not satisfy (launchd refuses the job, error 138)
ABSENT_DT = ('filesystems:e-apfs',)


def read_list(path):
    needs = []
    for n, line in enumerate(open(path), 1):
        line = line.split('#', 1)[0].split()
        if not line: continue
        if len(line) != 3: raise ValueError('%s:%d: want JOB PROVIDER SERVICE, got %d fields' % (path, n, len(line)))
        needs.append(tuple(line))
    if not needs: raise ValueError('%s: no needs' % path)
    return needs


def load_root(root):
    with open(root + '/System/Library/xpc/launchd.plist', 'rb') as f: jobs = plistlib.load(f)['LaunchDaemons']
    ov = {}
    if os.path.exists(root + OVERRIDES):
        with open(root + OVERRIDES, 'rb') as f: ov = plistlib.load(f)
    by = {}
    for j in jobs.values(): by.setdefault(j.get('Label'), []).append(j)
    return by, ov


def is_on(label, by, ov):
    return bool(by.get(label)) and ov.get(label) is not True


def why_not(provider, service, by, ov):
    """None when PROVIDER can serve SERVICE on this root, else the reason."""
    js = by.get(provider)
    if not js: return 'not in launchd.plist'
    if ov.get(provider) is True: return 'turned off by a launchctl override (%s)' % OVERRIDES
    lim = [l for j in js for l in (j.get('_LimitLoadToDeviceTree') or []) if l in ABSENT_DT]
    if lim: return 'limited to %s, which the S9 does not have' % lim[0]
    if not any(service in (j.get('MachServices') or {}) for j in js): return 'does not vend %s' % service
    return None


def check(needs, by, ov, out=print):
    bad = 0
    for job, provider, service in needs:
        if not is_on(job, by, ov):
            out('info  %s is off: its need for %s (%s) not checked' % (job, provider, service)); continue
        why = why_not(provider, service, by, ov)
        if why: out('FAIL  %s is on but %s (%s) is %s' % (job, provider, service, why)); bad += 1
        else: out('ok    %s has %s (%s)' % (job, provider, service))
    return bad


def main(argv):
    args = [a for a in argv[1:] if not a.startswith('--')]
    lst = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'lists', 'job-needs.list')
    if '--list' in argv:
        lst = argv[argv.index('--list') + 1]; args.remove(lst)
    if len(args) != 1: print(__doc__); return 2
    try: by, ov = load_root(args[0])
    except (OSError, KeyError, plistlib.InvalidFileException) as e: print('job-needs: cannot read the root: %s' % e); return 2
    try: needs = read_list(lst)
    except (OSError, ValueError) as e: print('job-needs: bad list: %s' % e); return 2
    return 1 if check(needs, by, ov) else 0


if __name__ == '__main__': sys.exit(main(sys.argv))
