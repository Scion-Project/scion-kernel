#!/usr/bin/env python3
"""job-needs-test.py : job-needs.py on made-up roots (no phone, no Apple files).

Each case is a root's launchd jobs and launchctl overrides and the lines job-needs.py must fail. The same cases are then run
against deliberately broken checkers (one rule dropped each); every broken checker must get at least one case wrong, so a rule
cannot be lost without this test failing. The shipped list is checked too: it parses and names the three needs found on a phone."""
import importlib.util, os, plistlib, subprocess, sys, tempfile

H = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('job_needs', os.path.join(H, 'job-needs.py'))
jn = importlib.util.module_from_spec(spec); spec.loader.exec_module(jn)

NEEDS = [('c.homed', 'c.rapportd', 'svc.CompanionLink'), ('c.fileindexerd', 'c.dasd', 'svc.das'),
         ('c.fileindexerd', 'c.space', 'svc.space')]


def job(label, *services, limit=None):
    j = {'Label': label, 'ProgramArguments': ['/x/' + label]}
    if services: j['MachServices'] = {s: True for s in services}
    if limit: j['_LimitLoadToDeviceTree'] = [limit]
    return j


ALL = [job('c.homed', 'svc.homed'), job('c.rapportd', 'svc.CompanionLink', 'svc.other'), job('c.fileindexerd', 'svc.fi'),
       job('c.dasd', 'svc.das'), job('c.space', 'svc.space')]


def without(*labels): return [j for j in ALL if j['Label'] not in labels]


def swap(label, new): return [new if j['Label'] == label else j for j in ALL]


# name, jobs, overrides, the (job, provider) pairs that must FAIL
CASES = [
    ('everything on', ALL, {}, []),
    ('overrides that turn nothing off', ALL, {'c.rapportd': False, 'c.dasd': False}, []),
    ('rapportd off by override (the homed growth)', ALL, {'c.rapportd': True}, [('c.homed', 'c.rapportd')]),
    ('rapportd not in launchd.plist', without('c.rapportd'), {}, [('c.homed', 'c.rapportd')]),
    ('dasd in the stop-gap list (the indexing task refused)', without('c.dasd'), {}, [('c.fileindexerd', 'c.dasd')]),
    ('spaceattributiond limited to an APFS device tree', swap('c.space', job('c.space', 'svc.space', limit='filesystems:e-apfs')), {},
     [('c.fileindexerd', 'c.space')]),
    ('a device-tree limit the S9 meets is fine', swap('c.dasd', job('c.dasd', 'svc.das', limit='wlan')), {}, []),
    ('provider on but not vending the service', swap('c.dasd', job('c.dasd', 'svc.unrelated')), {}, [('c.fileindexerd', 'c.dasd')]),
    ('both of fileindexerd\'s providers off', without('c.dasd', 'c.space'), {},
     [('c.fileindexerd', 'c.dasd'), ('c.fileindexerd', 'c.space')]),
    ('fileindexerd off: its needs are not checked', without('c.fileindexerd', 'c.dasd', 'c.space'), {}, []),
    ('fileindexerd off by override: not checked', without('c.dasd'), {'c.fileindexerd': True}, []),
    ('homed off, rapportd off', without('c.homed', 'c.rapportd'), {}, []),
]


def run(check, jobs, ov):
    by = {}
    for j in jobs: by.setdefault(j['Label'], []).append(j)
    lines = []
    check(NEEDS, by, ov, out=lines.append)
    return sorted((l.split()[1], l.split()[5]) for l in lines if l.startswith('FAIL')), lines


def wrong_cases(check):
    return [name for name, jobs, ov, want in CASES if run(check, jobs, ov)[0] != sorted(want)]


def broken(**repl):
    """check() with one helper replaced."""
    def check(needs, by, ov, out=print):
        saved = {k: getattr(jn, k) for k in repl}
        for k, v in repl.items(): setattr(jn, k, v)
        try: return jn.check(needs, by, ov, out)
        finally:
            for k, v in saved.items(): setattr(jn, k, v)
    return check


def no_override(provider, service, by, ov): return jn.__dict__['_why'](provider, service, by, {})
def no_limit(provider, service, by, ov):
    by = {k: [{x: y for x, y in j.items() if x != '_LimitLoadToDeviceTree'} for j in v] for k, v in by.items()}
    return jn.__dict__['_why'](provider, service, by, ov)
def no_service(provider, service, by, ov):
    w = jn.__dict__['_why'](provider, service, by, ov)
    return None if w and w.startswith('does not vend') else w
def any_limit(provider, service, by, ov):
    w = jn.__dict__['_why'](provider, service, by, ov)
    return w or ('limited' if any('_LimitLoadToDeviceTree' in j for j in by.get(provider, [])) else None)
jn._why = jn.why_not

BROKEN = [
    ('overrides ignored for the provider', broken(why_not=no_override)),
    ('device-tree limit ignored', broken(why_not=no_limit)),
    ('vended service not looked at', broken(why_not=no_service)),
    ('every device-tree limit refused', broken(why_not=any_limit)),
    ('provider always fine', broken(why_not=lambda *a: None)),
    ('a job that is off still checked', broken(is_on=lambda label, by, ov: True if label in ('c.homed', 'c.fileindexerd') else jn.__dict__['_on'](label, by, ov))),
    ('override ignored for the job itself', broken(is_on=lambda label, by, ov: bool(by.get(label)))),
]
jn._on = jn.is_on

fail = 0
def chk(name, good, detail=''):
    global fail
    print(('ok    ' if good else 'FAIL  ') + name + ('' if good or not detail else ': ' + detail)); fail |= (not good)

w = wrong_cases(jn.check); chk('the checker: %d made-up roots' % len(CASES), not w, 'wrong on %s' % w)
for name, b in BROKEN:
    w = wrong_cases(b); chk('broken checker caught (%s): wrong on %d case(s)' % (name, len(w)), bool(w), 'passes every case')

# the tool end to end, on files
with tempfile.TemporaryDirectory() as t:
    def mk(name, jobs, ov=None):
        r = os.path.join(t, name); os.makedirs(r + '/System/Library/xpc'); os.makedirs(r + os.path.dirname(jn.OVERRIDES))
        plistlib.dump({'LaunchDaemons': {'/L/%d.plist' % i: j for i, j in enumerate(jobs)}}, open(r + '/System/Library/xpc/launchd.plist', 'wb'), fmt=plistlib.FMT_BINARY)
        if ov is not None: plistlib.dump(ov, open(r + jn.OVERRIDES, 'wb'), fmt=plistlib.FMT_BINARY)
        return r
    real = lambda l, *s, **k: job('com.apple.' + l, *s, **k)
    good = [real('homed'), real('rapportd', 'com.apple.CompanionLink'), real('fileindexerd', 'com.apple.FileIndexer'),
            real('dasd', 'com.apple.duetactivityscheduler'), real('spaceattributiond', 'com.apple.spaceattributiond')]
    def tool(*a): p = subprocess.run([sys.executable, '-I', os.path.join(H, 'job-needs.py'), *a], capture_output=True, text=True); return p.returncode, p.stdout
    rc, out = tool(mk('good', good, {})); chk('tool: shipped list, good root: exit 0, 2 ok', rc == 0 and out.count('ok    ') == 2, out)
    rc, out = tool(mk('noov', good)); chk('tool: no override file is fine', rc == 0, out)
    rc, out = tool(mk('rp', good, {'com.apple.rapportd': True})); chk('tool: rapportd overridden off: exit 1, one FAIL naming homed', rc == 1 and out.count('FAIL') == 1 and 'com.apple.homed is on but com.apple.rapportd' in out, out)
    rc, out = tool(mk('das', good[:3] + good[4:], {})); chk('tool: dasd off: exit 1, FAIL naming fileindexerd', rc == 1 and 'com.apple.fileindexerd is on but com.apple.dasd' in out, out)
    apfs = mk('apfs', good[:4] + [real('spaceattributiond', 'com.apple.spaceattributiond', limit='filesystems:e-apfs')], {})
    rc, out = tool(apfs); chk('tool: shipped list, spaceattributiond APFS-limited as shipped: exit 0 (not a need)', rc == 0 and 'FAIL' not in out, out)
    sl = os.path.join(t, 'sa.list'); open(sl, 'w').write('com.apple.fileindexerd com.apple.spaceattributiond com.apple.spaceattributiond\n')
    rc, out = tool(apfs, '--list', sl); chk('tool: a listed provider limited to another device tree: exit 1', rc == 1 and 'limited to filesystems:e-apfs' in out, out)
    rc, out = tool(mk('fioff', [good[0], good[1]], {})); chk('tool: fileindexerd off (today\'s default): exit 0, 1 info', rc == 0 and out.count('info  ') == 1, out)
    rc, out = tool(os.path.join(t, 'nothing')); chk('tool: no root: exit 2', rc == 2, out)
    bl = os.path.join(t, 'bad.list'); open(bl, 'w').write('a b\n')
    p = subprocess.run([sys.executable, '-I', os.path.join(H, 'job-needs.py'), os.path.join(t, 'good'), '--list', bl], capture_output=True, text=True)
    chk('tool: a malformed list is refused', p.returncode == 2 and 'want JOB PROVIDER SERVICE' in (p.stdout + p.stderr), p.stdout + p.stderr)
    el = os.path.join(t, 'empty.list'); open(el, 'w').write('# nothing\n')
    p = subprocess.run([sys.executable, '-I', os.path.join(H, 'job-needs.py'), os.path.join(t, 'good'), '--list', el], capture_output=True, text=True)
    chk('tool: an empty list is refused (never a silent pass)', p.returncode == 2, p.stdout + p.stderr)

needs = jn.read_list(os.path.join(H, 'lists', 'job-needs.list'))
pairs = {(a, b) for a, b, _ in needs}
chk('shipped list: homed needs rapportd, fileindexerd needs dasd',
    pairs >= {('com.apple.homed', 'com.apple.rapportd'), ('com.apple.fileindexerd', 'com.apple.dasd')}, str(needs))
chk('shipped list: fileindexerd does not need spaceattributiond (it scans without it; SAF is unsupported on HFS+)',
    ('com.apple.fileindexerd', 'com.apple.spaceattributiond') not in pairs, str(needs))
print('JOB-NEEDS-TEST: ' + ('FAIL' if fail else 'PASS')); sys.exit(1 if fail else 0)
