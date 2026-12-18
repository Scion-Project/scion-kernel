#!/usr/bin/env python3
"""gate report.py RUNDIR [--quick]: one verdict for a gate run.

Reads RUNDIR/results/*.json (written by the suites), gate/thresholds.json, gate/baseline/baseline.json and
gate/allow/*; writes RUNDIR/report.json and RUNDIR/report.txt. Verdict PASS when no item FAILs; an item that
fails and is listed in the baseline's known_fail stays KNOWN-FAIL (reported, does not fail the run); a
known-fail item that passes is reported FIXED. A missing result is MISSING and fails the run (a suite that
did not run proves nothing). Shots whose phone clock is near or between wallpaper phases are INCONCLUSIVE
(py/phase.py): with no FAIL the verdict is INCONCLUSIVE, which neither passes nor promotes (re-shoot inside a phase
window). Exit 0 on PASS, 1 otherwise.
"""
import glob, json, os, re, sys

G = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def load(p, default=None):
    try:
        return json.load(open(p))
    except (OSError, ValueError):
        return default


def regexes(path):
    out = []
    for l in open(path):
        l = l.split('#', 1)[0].strip()
        if l: out.append(re.compile(l))
    return out


def scoped_crashes(run, sigs, entries):
    """-> (signatures let through, notes). Each crash_scoped entry: sig (exact), issue, scope ("walk-step": within
    seconds after the start of one of the cc walk's steps named in steps; "first-boot": within seconds of the run's
    console log start), max (occurrences per run)."""
    times = load(os.path.join(run, 'results', 'crash-times.json'))
    ok, notes = set(), []
    def ts(t): h, m, s = map(int, t.split(':')); return h * 3600 + m * 60 + s
    for sig in sigs:
        e = next((e for e in entries if e.get('sig') == sig), None)
        if not e: continue
        if not times:
            notes.append('%s: no crash times recorded, scope not checked (stays new)' % sig); continue
        occ = [c['t'] for c in times.get('crashes', []) if c['sig'] == sig]
        if not occ or len(occ) > e.get('max', 1):
            notes.append('%s: %d times > %d allowed (%s, stays new)' % (sig, len(occ), e.get('max', 1), e.get('issue'))); continue
        if e.get('scope') == 'first-boot':
            st = times.get('log_start')
            inside = bool(st) and all((ts(t) - ts(st)) % 86400 <= e.get('seconds', 300) for t in occ)
        elif e.get('scope') == 'walk-step':
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import ccsteps
            starts = [a for a, b, nm in ccsteps.steps(run) if nm in e.get('steps', [])]
            inside = bool(starts) and all(any(0 <= (ts(t) - a) % 86400 <= e.get('seconds', 60) for a in starts) for t in occ)
        else:
            inside = False
        if inside:
            ok.add(sig); notes.append('%s x%d at %s (%s, %s)' % (sig, len(occ), ','.join(occ), e.get('scope'), e.get('issue')))
        else:
            notes.append('%s at %s: outside its scope %s (%s, stays new)' % (sig, ','.join(occ), e.get('scope'), e.get('issue')))
    return ok, notes


GESTURES = ('flicks', 'settings', 'openclose', 'switcher')


def stable_fps():
    """The promoted stable's fps reference (channel/promote.sh writes STABLE/fps.json with raise_ref)."""
    return load(os.path.join(os.environ.get('GATE_STABLE_DIR', os.path.expanduser('~/s9/channels/stable')), 'fps.json'))


def raise_ref(base_entry, prev, run_fps, image, phone, run):
    """The fps reference after a promote, ONE-WAY: per gesture fps = max(current reference, the promoted run) and
    gt33 = min(...), so a build that passed a little under never becomes the bar. The current reference is the previous
    STABLE/fps.json while it was raised from the same baseline.json measurement, else that measurement. Lowering a bar
    is only done by a several-run re-baseline commit (tools/fps-baseline.py --write)."""
    out = dict(image=image, phone=phone, run=run, fps={})
    for g in GESTURES:
        b = (base_entry or {}).get(g); c = run_fps.get(g)
        if not b or not c: continue
        cur = (prev or {}).get('fps', {}).get(g)
        if not cur or prev.get('phone') != phone or cur.get('baseline_run') != b.get('run'):
            cur = dict(fps=b['fps'], gt33=b['gt33'], ref='baseline %s' % b.get('image', b.get('run')))
        f = max(cur['fps'], c['fps']); t = min(cur['gt33'], c['gt33'])
        out['fps'][g] = dict(fps=round(f, 2), gt33=round(t, 2), baseline_run=b.get('run'),
                             ref=cur['ref'] if (f, t) == (cur['fps'], cur['gt33']) else 'raised by %s (%s)' % (image, run))
    return out


def judge(run, quick=False, base=None, th=None, stable=None):
    th = th or load(os.path.join(G, 'thresholds.json'))
    if stable is None and base is None: stable = stable_fps()
    base = base or load(os.path.join(G, 'baseline', 'baseline.json'), {})
    R = lambda n: load(os.path.join(run, 'results', n + '.json'))
    items = []

    def item(name, ok, detail, numbers=None):
        items.append(dict(item=name, ok=None if ok is None else bool(ok), detail=detail, numbers=numbers or {}))

    # boot
    b = R('boot')
    if b is None: item('boot', None, 'MISSING')
    else: item('boot', b['ok'], 'backboardd proven %s, SpringBoard native %s, bridge %s, markers %s, not allowed %s' % (
        b['backboardd_proven'], b['springboard_native'], b['bridge'], b['markers'], b['not_allowed']))
    # lock cycles
    lk = R('lock'); t = th['lock']; need = t['quick_cycles'] if quick else t['cycles']
    if lk is None: item('lock', None, 'MISSING')
    else:
        n = len(lk); lost = sum(int(c.get('extra', 0)) > 0 for c in lk); nd = sum(c.get('dark') == '0' for c in lk)
        slow = [c for c in lk if c.get('wake_s') not in (None, '', '-') and float(c['wake_s']) > t['wake_s_max']]
        nowake = sum(c.get('wake_s') in (None, '', '-') for c in lk)
        ok = n >= need and lost <= t['lost_wake_max'] and nd <= t['not_dark_max'] and not slow and not nowake
        item('lock', ok, '%d/%d cycles; wake press lost %d; not dark at lock %d; wake > %ss %d; no display-on seen %d' % (
            n, need, lost, nd, t['wake_s_max'], len(slow), nowake), dict(cycles=n, lost=lost, not_dark=nd, slow=len(slow)))
    # fps
    phone = (load(os.path.join(run, 'meta.json'), {}) or {}).get('phone')
    fa = R('fps'); t = th['fps']; bf = base.get('fps_by_phone', {}).get(phone) or base.get('fps', {})
    if fa is None: item('fps', None, 'MISSING')
    else:
        # the reference follows stable, one way (18 Dec): baseline.json's several-run measurement of a stable, raised (never
        # lowered) by each promoted stable's own run (STABLE/fps.json, promote.sh -> raise_ref) while that file was made from
        # this same measurement; the run-to-run spread is always baseline.json's (a property of the method and phone).
        sf = stable if stable and stable.get('phone') == phone else None
        for g in GESTURES:
            c = fa.get(g); r = bf.get(g)
            if r: r = dict(r, ref=r.get('ref') or '%s, %d run(s)' % (r.get('image', r.get('run', 'baseline')), len(r.get('runs', [])) or 1))
            s = (sf or {}).get('fps', {}).get(g)
            if r and s and s.get('baseline_run') == r.get('run'):
                r = dict(r, fps=s['fps'], gt33=s['gt33'], ref='%s; stable %s' % (r['ref'] if s['ref'].startswith('baseline') else s['ref'], sf.get('image')))
            if not c: item('fps.' + g, None, 'MISSING round'); continue
            if not r: item('fps.' + g, True, '%.2f fps, >33.3 ms %.1f%% (no baseline)' % (c['fps'], c['gt33'])); continue
            margin = max(t['fps_drop_min'], t['fps_drop_spread'] * r.get('spread', 0))
            gm = max(t['gt33_rise'], t['fps_drop_spread'] * r.get('gt33_spread', 0))
            ok = c['fps'] >= r['fps'] - margin and c['gt33'] <= r['gt33'] + gm
            item('fps.' + g, ok, '%.2f fps vs %.2f (-%.2f allowed); >33.3 ms %.1f%% vs %.1f%% (+%.1f allowed) [ref %s]' % (
                c['fps'], r['fps'], margin, c['gt33'], r['gt33'], gm, r['ref']), dict(fps=c['fps'], gt33=c['gt33'], base_fps=r['fps'], base_gt33=r['gt33'], ref=r['ref']))
    # stress (and the whole run window for kills / loops)
    exits = regexes(os.path.join(G, 'allow', 'exits.allow'))
    for name, key in (('faultleg', 'faultleg'), ('stress', 'stress'), ('idle', 'idle')):
        w = R(key); t = th[key]
        if w is None: item(name, None, 'MISSING'); continue
        c = w['counts']; bad = []
        for k, v in t.items():
            if k.endswith('_max'):
                f = k[:-4]
                val = len(w.get(f, {})) if f == 'crash_loops' else c.get(f, 0)
                if f == 'extra_press': val = w.get('extra', 0)
                if val > v: bad.append('%s %d > %d' % (f, val, v))
        kills = {p: n for p, n in w.get('kills', {}).items() if n > 1 and not any(x.fullmatch(p) for x in exits)}
        crashx = {p: n for p, n in w.get('crash_exits', {}).items() if not any(x.fullmatch(p) for x in exits)}
        if kills: bad.append('killed: %s' % kills)
        if crashx: bad.append('crash exits: %s' % crashx)
        dur = w.get('seconds', 0); need = t['quick_seconds'] if quick else t['seconds']
        if dur < need * 0.95: bad.append('ran %d s < %d s' % (dur, need))
        item(name, not bad, '; '.join(bad) or 'ran %d s: %s' % (dur, ', '.join('%s %d' % kv for kv in sorted(c.items())) or 'no events'),
             dict(c, seconds=dur))
    # heat
    h = R('heat'); t = th['heat']
    if h is None: item('heat', None, 'MISSING')
    else: item('heat', not h.get('hot_stop') and (h.get('max') or 0) <= t['max_c'], 'max big %.1f C (limit %.1f), hot stop %s' % (
        h.get('max') or 0, t['max_c'], h.get('hot_stop', False)), dict(max=h.get('max')))
    # crash signatures
    cs = R('crash')
    if cs is None: item('crash', None, 'MISSING')
    else:
        known = regexes(os.path.join(G, 'allow', 'crash-known.txt')) + [re.compile(re.escape(s)) for s in base.get('crash_sigs', [])]
        new = [s for s in cs if not any(k.fullmatch(s) for k in known)]
        # known only within a scope (baseline.json crash_scoped, train 32): a signature stable shows at one place, let
        # through only there and only as often as stable shows it; anywhere else, more often, or with no times: new
        scoped_ok, scoped_notes = scoped_crashes(run, [s for s in new], base.get('crash_scoped') or [])
        new = [s for s in new if s not in scoped_ok]
        item('crash', len(new) <= th['crash']['new_signatures_max'], 'new signatures: %s%s' % (new or 'none', ('; known in scope: ' + '; '.join(scoped_notes)) if scoped_notes else ''),
             dict(new=len(new), all=len(cs), scoped=scoped_notes))
    # shots
    sh = R('shots')
    for s in ('home', 'lock', 'settings'):
        r = (sh or {}).get(s)
        pi = (sh or {}).get('_phase') or {}
        if r is None and pi.get('inconclusive'):
            item('shot.' + s, None, pi['inconclusive'], dict(inconclusive=True)); continue
        if r is None: item('shot.' + s, None, 'MISSING' + ((': ' + pi['missing_reason']) if pi.get('missing_reason') else '')); continue
        ph = (' [%s refs]' % r['phase']) if r.get('phase') else ''
        item('shot.' + s, r['ok'], ('ssim %.3f%s; ' % (r['ssim'], ph)) + ('; '.join(r['fails']) or 'within thresholds'), dict(phase=r.get('phase', 'day')))
    # panel gamma really sent (MTP read at boot, CA/B1 read back at 3 levels)
    pn = R('panel')
    if pn is None: item('panel', None, 'MISSING')
    else: item('panel', pn['ok'], pn['detail'])
    # Control Centre and the walk (ccfreeze-1217; the rule since train 32 in py/ccsteps.py): Control Centre's own steps
    # strictly (no frame over stall_ms, no render-thread compile of compile_ms or more); the rest of the walk against
    # stable's worst for the same steps (baseline.json "cc_steps"); no hang. Absolute numbers are reported either way.
    cc = R('cc'); t = th.get('cc', {})
    if cc is None: item('cc', None, 'MISSING')
    else:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import ccsteps
        bb = cc.get('backboardd') or {}; sh = cc.get('shots') or {}
        n2c, comp = bb.get('n2c_max', 0.0), bb.get('compile_max', 0.0)
        fails = []
        if cc.get('hang'): fails.append('HANG: %s' % cc['hang'])
        if cc.get('recording'): fails.append('RECORDING started by the walk: %s' % cc['recording'])
        if not bb.get('reports'): fails.append('no backboardd frame reports')
        sf, notes = ccsteps.judge(cc, run, (base.get('cc_steps') or {}).get('steps') or {}, t)
        fails += sf
        if cc.get('walk_steps', 0) < t.get('walk_steps_min', 60): fails.append('walk %d steps < %d' % (cc.get('walk_steps', 0), t.get('walk_steps_min', 60)))
        if not quick and (cc.get('home_cycles', 0) < t.get('home_cycles', 20) or cc.get('lock_cycles', 0) < t.get('lock_cycles', 10)):
            fails.append('cycles %s+%s too few' % (cc.get('home_cycles'), cc.get('lock_cycles')))
        if not sh: fails.append('no Control Centre shots')
        else:
            if sh['open_vs_home_layout'] > t.get('open_layout_max', 0.6): fails.append('Control Centre not drawn (layout %.2f vs Home)' % sh['open_vs_home_layout'])
            if sh['closed_vs_home_layout'] < t.get('closed_layout_min', 0.6): fails.append('Home not back after Control Centre (layout %.2f)' % sh['closed_vs_home_layout'])
            if sh['open_black'] > t.get('open_black_max', 0.6) or sh['open_clip'] > t.get('open_clip_max', 0.3): fails.append('Control Centre shot black %.2f clip %.2f' % (sh['open_black'], sh['open_clip']))
        st = bb.get('stalls') or []
        absolute = 'backboardd frame max %.0f ms, render-thread compile max %.0f ms, %d reports over %.0f/%.0f' % (
            n2c, comp, len(st), t.get('stall_ms', 250.0), t.get('compile_ms', 30.0))
        item('cc', not fails, ('; '.join(fails) + '; ' + absolute) if fails else 'walk %d steps, %d+%d Control Centre cycles: %s; Control Centre clean; held to stable elsewhere%s; shots ok' % (
            cc.get('walk_steps', 0), cc.get('home_cycles', 0), cc.get('lock_cycles', 0), absolute, (' (' + '; '.join(notes) + ')') if notes else ''),
            dict(n2c_max=n2c, compile_max=comp, stalls=len(st), first_stalls=st[:5], within_stable=notes))
    # console: silent > 60 s = re-enumerate the phone's port; back = a console stall (host-side bug, reported), still silent = hang
    cw = R('console')
    if cw is None: item('console', None, 'MISSING')
    elif cw.get('hang'): item('console', False, 'HANG at %s: %s' % (cw['hang']['at'], cw['hang']['detail']))
    else: item('console', True, ('%d console stall(s) cleared by a USB re-enumeration (not hangs): %s' % (len(cw['stalls']), ', '.join(
        '%s (%s bytes lost)' % (x['at'], x['lost']) for x in cw['stalls']))) if cw['stalls'] else 'never silent > 60 s', dict(stalls=len(cw['stalls'])))
    # lock/unlock drift: after the lock cycles, lock screen + Home pictures and the panel readback equal to cycle 0
    ld = R('lockdrift')
    if ld is None: item('lockdrift', None, 'MISSING')
    elif ld.get('inconclusive'): item('lockdrift', None, ld['detail'], dict(inconclusive=True))
    else: item('lockdrift', ld['ok'], ld['detail'])
    # lock-transition tear
    tr = R('tear')
    if tr is None: item('tear', None, 'MISSING')
    else: item('tear', tr['ok'], tr['detail'])

    kf = set(base.get('known_fail', []))
    fail = inc = False
    for it in items:
        if it['ok'] is None and it['numbers'].get('inconclusive'): it['status'] = 'INCONCLUSIVE'; inc = True
        elif it['ok'] is None: it['status'] = 'MISSING'; fail = True
        elif it['ok'] and it['item'] in kf and it['numbers'].get('phase', 'day') != 'day':
            # a known fail judged against another phase's refs (taken on the stable image, fail and all) proves nothing
            it['status'] = 'KNOWN-FAIL'; it['detail'] += ' (%s refs carry the known fail: not judged)' % it['numbers']['phase']
        elif it['ok']: it['status'] = 'FIXED' if it['item'] in kf else 'PASS'
        elif it['item'] in kf: it['status'] = 'KNOWN-FAIL'
        else: it['status'] = 'FAIL'; fail = True
    return dict(verdict='FAIL' if fail else 'INCONCLUSIVE' if inc else 'PASS', quick=quick, items=items, baseline=base.get('image', {}))


if __name__ == '__main__':
    run = sys.argv[1]; quick = '--quick' in sys.argv
    r = judge(run, quick)
    meta = load(os.path.join(run, 'meta.json'), {})
    r['meta'] = meta
    if quick and r['verdict'] == 'PASS': r['verdict'] = 'PASS-QUICK'   # a quick run never promotes
    json.dump(r, open(os.path.join(run, 'report.json'), 'w'), indent=1)
    with open(os.path.join(run, 'report.txt'), 'w') as f:
        f.write('SCION GATE %s  %s\n' % (r['verdict'], ' '.join('%s=%s' % kv for kv in sorted(meta.items()))))
        f.write('baseline: %s\n' % json.dumps(r['baseline']))
        for it in r['items']:
            f.write('%-10s %-16s %s\n' % (it['status'], it['item'], it['detail']))
    print(open(os.path.join(run, 'report.txt')).read(), end='')
    sys.exit(0 if r['verdict'].startswith('PASS') else 1)
