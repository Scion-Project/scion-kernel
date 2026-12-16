#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""launchd-jobset-test.py : launchd_jobset.py's rule, and its two callers (steps.d/edit-launchd.py, the build; ../speed/edit-s1.py,
an existing image) on made-up roots. The callers must agree on which jobs are off, run twice without a change, leave the two
exceptions alone (a job in both plists; a job started through hakios-inject), and put a job back when the lists stop naming it.
Job names here are invented or are the Labels the lists carry; no file of iOS is read. Runs on any host (chown is a no-op here)."""
import os, plistlib, subprocess, sys, tempfile

H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, H)
import launchd_jobset as js

LAUNCHD = os.path.join(H, 'steps.d', 'edit-launchd.py')
S1 = os.path.join(H, '..', 'speed', 'edit-s1.py')
fails = 0


def check(what, ok, detail=''):
    global fails
    print(('ok    ' if ok else 'FAIL  ') + what + ('' if ok else '  ' + str(detail)))
    fails += not ok


def key(name):
    return '/System/Library/LaunchDaemons/%s.plist' % name


def job(lab, *prog, **more):
    j = {'Label': lab, 'ProgramArguments': list(prog) or ['/usr/libexec/' + lab.split('.')[-1]]}
    j.update(more)
    return j


def stock():
    """A made-up launchd.plist: one job per way of being named, and the cases that are not."""
    return {
        key('com.apple.CommCenter'): job('com.apple.CommCenter'),                      # hw, by Label and key
        key('odd-name'): job('com.apple.fairplayd.H2'),                                # hw, by Label only
        key('com.apple.nearbyd'): {'ProgramArguments': ['/usr/libexec/nearbyd']},      # hw, by key (no Label)
        key('com.apple.aned'): job('com.apple.aned.other'),                            # bp key
        key('com.apple.bluetoothd'): job('com.apple.bluetoothd', _PanicOnCrash=True),  # hw + bp key
        key('com.example.gap'): job('com.example.gap', _PanicOnCrash=True),          # stop-gap Label
        key('com.example.loop'): job('com.example.loop'),                              # crash-loop Label (min)
        key('com.example.hog'): job('com.example.hog'),                                # hog Label (min + hogs)
        key('com.example.trim'): job('com.example.trim'),                              # a trim list's Label (edit-s1)
        key('com.example.plain'): job('com.example.plain', _PanicOnCrash=True),        # nobody names it
        key('com.example.gapper'): job('com.example.gap.not'),                         # a Label that only starts like one
        'not-a-dict': 'x',
    }


def lists(d, stopgap=('com.example.gap',)):
    def w(name, lines):
        with open(os.path.join(d, name), 'w') as f:
            f.write('# a comment\n\n' + ''.join(l + '   # why\n' for l in lines))
    w('daemons-hw.list', ['CommCenter', 'fairplayd', 'com.apple.nearbyd', 'bluetoothd'])
    w('daemons-bp.keys', [key('com.apple.aned'), key('com.apple.bluetoothd')])
    w('daemons-crashloop.list', ['com.example.loop'])
    w('daemons-hogs.list', ['com.example.hog'])
    w('daemons-stopgap.list', list(stopgap))
    w('launchd-override-disabled.list', ['com.example.a true', 'com.example.b false'])
    w('empty.list', [])
    w('trim.list', ['com.example.trim', 'com.example.absent'])
    return d


def root(d, jobs, disabled=None, fmt=plistlib.FMT_BINARY):
    x = os.path.join(d, 'System/Library/xpc')
    os.makedirs(x)
    with open(os.path.join(x, 'launchd.plist'), 'wb') as f:
        plistlib.dump({'LaunchDaemons': jobs, 'Other': 1}, f, fmt=fmt)
    if disabled is not None:
        with open(os.path.join(x, 'launchd-disabled.plist'), 'wb') as f:
            plistlib.dump(disabled, f, fmt=fmt)
    return d


def state(r):
    x = os.path.join(r, 'System/Library/xpc')
    on = plistlib.load(open(os.path.join(x, 'launchd.plist'), 'rb'))
    try:
        off = plistlib.load(open(os.path.join(x, 'launchd-disabled.plist'), 'rb'))
    except FileNotFoundError:
        off = {}
    return on['LaunchDaemons'], off


def raw(r):
    out = {}
    for dp, _, fs in os.walk(r):
        for f in fs:
            out[os.path.relpath(os.path.join(dp, f), r)] = open(os.path.join(dp, f), 'rb').read()
    return out


def run(script, *args):
    """Run a caller as the build does, with chown made a no-op (the test is not root)."""
    code = 'import os,runpy,sys; os.chown=lambda *a,**k:None; sys.argv=sys.argv[1:]; runpy.run_path(sys.argv[0], run_name="__main__")'
    p = subprocess.run([sys.executable, '-c', code, script] + list(args), capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def names(d):
    return sorted(k.rsplit('/', 1)[-1].replace('.plist', '') for k in d)


# ---- the rule ----
with tempfile.TemporaryDirectory() as t:
    L = lists(t)
    check('read_list: comments, blank lines and trailing reasons are not entries',
          js.read_list(os.path.join(L, 'daemons-hw.list')) == ['CommCenter', 'fairplayd', 'com.apple.nearbyd', 'bluetoothd'])
    check('label: the Label, the key without one, the key for a job that is not a dictionary',
          js.label('k', {'Label': 'l'}) == 'l' and js.label('k', {}) == 'k' and js.label('k', 'x') == 'k')
    bp = js.JobSet.from_lists(L, 'bp')
    mn = js.JobSet.from_lists(L, 'min')
    mh = js.JobSet.from_lists(L, 'min', hogs=True)
    ns = js.JobSet.from_lists(L, 'bp', stopgap=False)
    S = stock()
    off = lambda s: names(k for k, j in S.items() if s.off(k, j))
    HW = ['com.apple.CommCenter', 'com.apple.bluetoothd', 'com.apple.nearbyd', 'odd-name']
    check('bp: the hardware list (key or Label substring), the bp keys and the stop-gaps',
          off(bp) == sorted(HW + ['com.apple.aned', 'com.example.gap']), off(bp))
    check('min: the hardware list, the crash loops and the stop-gaps; no bp key', off(mn) == sorted(HW + ['com.example.gap', 'com.example.loop']), off(mn))
    check('min with hogs: the hog list too', off(mh) == sorted(HW + ['com.example.gap', 'com.example.loop', 'com.example.hog']), off(mh))
    check('without the stop-gaps: none of them', off(ns) == sorted(HW + ['com.apple.aned']), off(ns))
    check('a Label is matched whole (com.example.gap.not is not com.example.gap)', not bp.off(key('com.example.gapper'), S[key('com.example.gapper')]))
    kp = js.JobSet.from_lists(L, 'bp', keep={'com.example.gap', key('com.apple.aned')})
    check('keep: by exact Label and by exact key; a kept job is named, kept, and not off',
          off(kp) == sorted(HW) and kp.named(key('com.example.gap'), S[key('com.example.gap')]) and kp.kept(key('com.apple.aned'), S[key('com.apple.aned')]), off(kp))
    try:
        js.JobSet.from_lists(L, 'all'); check('an unknown daemon set is refused', False)
    except ValueError:
        check('an unknown daemon set is refused', True)
    check('overrides: Label -> disabled', js.overrides(L) == {'com.example.a': True, 'com.example.b': False})

    jobs, dis = stock(), {}
    out, back = js.settle(jobs, dis, bp)
    check('settle: the named jobs move out, nothing comes back', names(out) == off(bp) and back == [] and names(dis) == off(bp))
    check('settle again: nothing moves', js.settle(jobs, dis, bp) == ([], []))
    out, back = js.settle(jobs, dis, ns)
    check('settle with a shorter set: the job no longer named comes back, without _PanicOnCrash',
          out == [] and names(back) == ['com.example.gap'] and '_PanicOnCrash' not in jobs[key('com.example.gap')])
    inj = {key('com.apple.bluetoothd'): job('com.apple.bluetoothd', js.INJECT, '/usr/lib/x.dylib', '/usr/sbin/bluetoothd')}
    dis2 = {}
    check('settle: a job started through hakios-inject stays although the lists name it', js.settle(inj, dis2, bp) == ([], []) and not dis2)
    both_on = {key('com.apple.aned'): job('com.apple.aned', '/step')}
    both_off = {key('com.apple.aned'): job('com.apple.aned', '/apple')}
    check('settle: a key in both plists is left in both',
          js.settle(both_on, both_off, bp) == ([], []) and both_on[key('com.apple.aned')]['ProgramArguments'] == ['/step']
          and both_off[key('com.apple.aned')]['ProgramArguments'] == ['/apple'])
    free_on = {key('com.example.plain'): job('com.example.plain', '/step')}
    free_off = {key('com.example.plain'): job('com.example.plain', '/apple')}
    check('settle: so is one the lists do not name (the disabled copy does not replace the other)',
          js.settle(free_on, free_off, bp) == ([], []) and free_on[key('com.example.plain')]['ProgramArguments'] == ['/step'] and len(free_off) == 1)
    pj = stock()
    check('drop_panic_on_crash: every job that has it, counted', js.drop_panic_on_crash(pj) == 3 and not any('_PanicOnCrash' in j for j in pj.values() if isinstance(j, dict)))

# ---- the two callers ----
with tempfile.TemporaryDirectory() as t:
    L = lists(os.path.join(t, 'lists')) if not os.makedirs(os.path.join(t, 'lists')) else None
    a = root(os.path.join(t, 'a'), stock()); b = root(os.path.join(t, 'b'), stock()); c = root(os.path.join(t, 'c'), stock())
    rc, o = run(LAUNCHD, a, L, '--set', 'bp')
    check('edit-launchd.py --set bp runs', rc == 0, o)
    rc, o2 = run(LAUNCHD, c, L)
    check('edit-launchd.py without --set is --set bp (its docstring, and 20-launchd.sh\'s default)', rc == 0 and state(c) == state(a) and o2 == o, o2)
    rc, o = run(S1, b, os.path.join(L, 'empty.list'), '--lists', L)
    check('edit-s1.py with an empty list runs', rc == 0, o)
    (ja, da), (jb, db) = state(a), state(b)
    check('the build step and edit-s1.py take the same jobs out', names(da) == names(db) and names(da) == sorted(HW + ['com.apple.aned', 'com.example.gap']), (names(da), names(db)))
    check('the build step drops _PanicOnCrash from every job left; edit-s1.py leaves a job it does not move as it is',
          '_PanicOnCrash' not in ja[key('com.example.plain')] and jb[key('com.example.plain')].get('_PanicOnCrash') is True)
    ov = plistlib.load(open(os.path.join(a, 'private/var/db/com.apple.xpc.launchd/disabled.plist'), 'rb'))
    ovb = plistlib.load(open(os.path.join(b, 'private/var/db/com.apple.xpc.launchd/disabled.plist'), 'rb'))
    check('both write the launchctl overrides', ov == ovb == {'com.example.a': True, 'com.example.b': False}, (ov, ovb))
    for r, script, extra in ((a, LAUNCHD, [L, '--set', 'bp']), (b, S1, [os.path.join(L, 'empty.list'), '--lists', L])):
        before = raw(r); rc, o = run(script, r, *extra)
        check('%s a second time: not a byte changes' % os.path.basename(script), rc == 0 and raw(r) == before, o)
    # a later feature step puts bluetoothd back through hakios-inject; both callers leave it
    for r, script, extra in ((a, LAUNCHD, [L, '--set', 'bp']), (b, S1, [os.path.join(L, 'empty.list'), '--lists', L])):
        x = os.path.join(r, 'System/Library/xpc')
        on = plistlib.load(open(os.path.join(x, 'launchd.plist'), 'rb')); off_ = plistlib.load(open(os.path.join(x, 'launchd-disabled.plist'), 'rb'))
        j = off_.pop(key('com.apple.bluetoothd')); j['ProgramArguments'] = [js.INJECT, '/usr/lib/hakios.bluetoothd.dylib'] + j['ProgramArguments']
        on['LaunchDaemons'][key('com.apple.bluetoothd')] = j
        plistlib.dump(on, open(os.path.join(x, 'launchd.plist'), 'wb'), fmt=plistlib.FMT_BINARY)
        plistlib.dump(off_, open(os.path.join(x, 'launchd-disabled.plist'), 'wb'), fmt=plistlib.FMT_BINARY)
        rc, o = run(script, r, *extra)
        jn, dn = state(r)
        check('%s after the Bluetooth step: the hakios-inject bluetoothd stays in launchd.plist' % os.path.basename(script),
              rc == 0 and key('com.apple.bluetoothd') in jn and key('com.apple.bluetoothd') not in dn, o)
    # the lists stop naming the stop-gap: it comes back; --keep keeps one on and says so
    L2 = lists(os.path.join(t, 'lists2'), stopgap=()) if not os.makedirs(os.path.join(t, 'lists2')) else None
    rc, o = run(LAUNCHD, a, L2, '--set', 'bp'); rc2, o2 = run(S1, b, os.path.join(L2, 'empty.list'), '--lists', L2)
    check('a stop-gap line gone: both put the job back', rc == 0 and rc2 == 0 and key('com.example.gap') in state(a)[0] and key('com.example.gap') in state(b)[0], o + o2)
    rc, o = run(LAUNCHD, a, L, '--set', 'bp', '--keep', 'com.example.gap,com.example.nobody')
    check('edit-launchd.py --keep: the job stays on, is reported kept and not as missing, and a keep that names no job is said',
          rc == 0 and key('com.example.gap') in state(a)[0] and 'kept on (--keep): com.example.gap' in o
          and '--keep names no job of this root: com.example.nobody' in o and 'not on this root' not in o, o)
    rc, o = run(S1, b, os.path.join(L, 'trim.list'), '--lists', L, '--keep', 'com.example.gap')
    jb, db = state(b)
    check('edit-s1.py LIST --keep: the list\'s Label goes out, the kept job stays, the absent Label is said',
          rc == 0 and key('com.example.trim') in db and key('com.example.gap') in jb and 'named but not on this root: com.example.absent' in o, o)
    before = raw(b); rc, o = run(S1, b, os.path.join(L, 'empty.list'), '--lists', L, '--dry-run')
    check('edit-s1.py --dry-run: says what it would do and writes nothing', rc == 0 and raw(b) == before and '1 jobs moved out, 1 put back' in o, o)
    rc, o = run(LAUNCHD, root(os.path.join(t, 'm'), stock()), L, '--set', 'min', '--hogs', '--no-stopgap')
    check('edit-launchd.py --set min --hogs --no-stopgap: crash loops and hogs out, stop-gap and bp key in',
          rc == 0 and names(state(os.path.join(t, 'm'))[1]) == sorted(HW + ['com.example.loop', 'com.example.hog']), o)
    xr = root(os.path.join(t, 'x'), stock(), fmt=plistlib.FMT_XML)
    rc, o = run(S1, xr, os.path.join(L, 'empty.list'), '--lists', L)
    check('edit-s1.py keeps an XML launchd.plist XML', rc == 0 and open(os.path.join(xr, 'System/Library/xpc/launchd.plist'), 'rb').read(6) == b'<?xml ', o)
    # --gpsd-off (20-launchd.sh's SCION_GPSD_JOBOFF, on by default): com.apple.gpsd disabled in disabled.plist, the job left in launchd.plist
    g = root(os.path.join(t, 'g'), dict(stock(), **{key('com.apple.gpsd'): job('com.apple.gpsd')}))
    ovp = os.path.join(g, 'private/var/db/com.apple.xpc.launchd/disabled.plist')
    ovl = lambda: plistlib.load(open(ovp, 'rb'))
    rc, o = run(LAUNCHD, g, L, '--set', 'bp', '--gpsd-off')
    check('edit-launchd.py --gpsd-off: com.apple.gpsd disabled, the list\'s overrides too, the job still in launchd.plist',
          rc == 0 and ovl() == {'com.example.a': True, 'com.example.b': False, 'com.apple.gpsd': True}
          and key('com.apple.gpsd') in state(g)[0], o)
    before = raw(g); rc, o = run(LAUNCHD, g, L, '--set', 'bp', '--gpsd-off')
    check('edit-launchd.py --gpsd-off twice: no change', rc == 0 and raw(g) == before and ovl().get('com.apple.gpsd') is True, o)
    rc, o = run(LAUNCHD, g, L, '--set', 'bp')
    check('edit-launchd.py without --gpsd-off: the entry it added is taken out again', rc == 0 and 'com.apple.gpsd' not in ovl(), o)
    plistlib.dump(dict(ovl(), **{'com.apple.gpsd': False}), open(ovp, 'wb'), fmt=plistlib.FMT_BINARY)
    rc, o = run(LAUNCHD, g, L, '--set', 'bp')
    check('edit-launchd.py without --gpsd-off: a hand-set enabled (False) entry is left alone', rc == 0 and ovl().get('com.apple.gpsd') is False, o)
    # 20-launchd.sh: SCION_GPSD_JOBOFF is on unless 0, or unless SCION_GPSD_OFF=0 (the phone test of 12 Dec passed: LOCATION.md).
    # The step itself, with an edit-launchd.py beside it that only says what it was given.
    sd = os.path.join(t, 'stepdir'); os.makedirs(sd)
    open(os.path.join(sd, '20-launchd.sh'), 'w').write(open(os.path.join(H, 'steps.d', '20-launchd.sh')).read())
    open(os.path.join(sd, 'edit-launchd.py'), 'w').write('import sys\nprint("ARGS", *sys.argv[1:])\n')
    def step(**env):
        e = {k: v for k, v in os.environ.items() if not k.startswith('SCION_GPSD_')}
        p = subprocess.run(['bash', os.path.join(sd, '20-launchd.sh'), '/nowhere'], env=dict(e, **env), capture_output=True, text=True)
        return p.returncode, p.stdout + p.stderr
    for env, off in (({}, True), ({'SCION_GPSD_JOBOFF': '1'}, True), ({'SCION_GPSD_JOBOFF': '0'}, False),
                     ({'SCION_GPSD_OFF': '0'}, False), ({'SCION_GPSD_OFF': '0', 'SCION_GPSD_JOBOFF': '1'}, True),
                     ({'SCION_GPSD_OFF': '1'}, True), ({'SCION_GPSD_OFF': '1', 'SCION_GPSD_JOBOFF': '0'}, False)):
        rc, o = step(**env)
        check('20-launchd.sh %s: edit-launchd.py is %s --gpsd-off' % (' '.join('%s=%s' % kv for kv in sorted(env.items())) or '(no variable)',
              'given' if off else 'not given'), rc == 0 and 'ARGS /nowhere' in o and ('--gpsd-off' in o.split()) is off, o)
    rc, o = step(SCION_GPSD_JOBOFF='yes')
    check('20-launchd.sh SCION_GPSD_JOBOFF=yes: refused, edit-launchd.py not run', rc != 0 and '0 or 1' in o and 'ARGS' not in o, o)

# ---- the repository's own lists ----
REAL = os.path.join(H, 'lists')
for s in js.SETS:
    w = js.JobSet.from_lists(REAL, s, hogs=True)
    check('lists/: the %s set reads (%d substrings, %d keys, %d Labels)' % (s, len(w.hw), len(w.keys), len(w.labels)), bool(w.hw))
bp = js.JobSet.from_lists(REAL, 'bp', stopgap=False)
hwonly = js.JobSet(js.read_list(os.path.join(REAL, 'daemons-hw.list')))
stray = [k for k in bp.keys if not hwonly.off(k, {})]
check('lists/: every key of daemons-bp.keys is one daemons-hw.list names (the list\'s own promise)', not stray, stray)
check('lists/: launchd-override-disabled.list reads', all(isinstance(v, bool) for v in js.overrides(REAL).values()) and js.overrides(REAL))
print('%d failure(s)' % fails)
sys.exit(1 if fails else 0)
