"""The cc leg, step by step (ccfreeze-1217, train 32).

suite/cc.sh walks every Liquid Glass surface (suite/walk.sh: marks-walk.txt, "HH:MM:SS walk NAME"), then opens and closes
Control Centre (marks-cc.txt: "HH:MM:SS cc cycles ...", then the three shots). mali-metal's reporter gives backboardd's
longest frame (new to commit) and its render thread's longest pipeline making once every ~10 s; a report covers the
time since the one before it, so it is put down to every step whose time overlaps that window.

The rule (report.py's cc item):
  - Control Centre (the walk's "cc ..." and "lock cc" steps, the cycles and the shots): strict. Any report there with a
    frame over stall_ms or a render-thread compile of compile_ms or more fails.
  - The rest of the walk is held to stable, not to an absolute: a report fails when its frame or compile is worse than
    stable's worst over the same steps by more than regress_pct AND regress_ms, or when it has a frame over stall_ms
    where stable had none. Stable's per-step worst (baseline.json "cc_steps") is measured once on a fresh stable
    install with this walk (ccsteps.py base RUN).
  - A report that cannot be put down to a step (no marks), or a maximum with no report behind it, fails: nothing is
    let through for want of data.
The absolute numbers are recorded in the report either way.

    ccsteps.py base RUN    stable's per-step worst from a cc run (RUN/results/cc.json's series, else the console log
                           named in RUN/marks-cc.txt), as JSON for baseline.json "cc_steps"
"""
import json, os, re, sys

MARK = re.compile(r'^(\d\d):(\d\d):(\d\d) (.*)$')


def tsec(t):
    h, m, s = map(int, t.split(':')[:3]); return h * 3600 + m * 60 + s


def is_cc(name):
    """Control Centre's own steps: held strictly."""
    return name.startswith('cc ') or name == 'lock cc' or name.startswith('cycles') or name.startswith('shots')


def steps(run):
    """[(start_s, end_s, name)] from the run's marks: the walk's steps, then 'cycles' and 'shots' from marks-cc.txt.
    Times wrap past midnight relative to the first mark."""
    out = []
    def read(path, pick):
        if not os.path.exists(path): return
        for l in open(path):
            m = MARK.match(l.strip())
            if not m: continue
            nm = pick(m.group(4))
            if nm: out.append([int(m.group(1)) * 3600 + int(m.group(2)) * 60 + int(m.group(3)), nm])
    read(os.path.join(run, 'marks-walk.txt'), lambda s: s[5:] if s.startswith('walk ') else None)
    read(os.path.join(run, 'marks-cc.txt'), lambda s: 'cycles' if s.startswith('cc cycles') else 'shots' if s.startswith('shot cc-') else None)
    if not out: return []
    t0 = out[0][0]
    for o in out: o[0] = t0 + (o[0] - t0) % 86400
    out.sort(key=lambda o: o[0])
    res = []
    for i, (t, nm) in enumerate(out):
        if nm == 'shots' and res and res[-1][2] == 'shots': continue   # one step for the three shots
        res.append([t, None, nm])
    for i in range(len(res)):
        res[i][1] = res[i + 1][0] if i + 1 < len(res) else res[i][0] + 60
    return [tuple(r) for r in res]


def window_steps(t, prev, st):
    """The steps a report at t (covering prev..t) overlaps."""
    if not st: return []
    t0 = st[0][0]
    t = t0 + (t - t0 + 3600) % 86400 - 3600; prev = t0 + (prev - t0 + 3600) % 86400 - 3600
    return [nm for a, b, nm in st if a < t and b > prev]


def series_of(cc):
    """[(t_s, prev_s, n2c, comp)] for backboardd: the recorded series, else the stall reports alone (each over the
    11 s before it: the reporter's period is 10-11.7 s; a wider window only adds steps, so it is stricter for
    Control Centre and only compares with more of stable's steps)."""
    bb = (cc or {}).get('backboardd') or {}
    ser = bb.get('series')
    if ser:
        out, prev = [], None
        for t, n2c, comp in ser:
            s = tsec(t); out.append((s, prev if prev is not None else s - 11, n2c, comp)); prev = s
        return out
    return [(tsec(x['t']), tsec(x['t']) - 11, x['n2c_ms'], x['compile_ms']) for x in bb.get('stalls') or []]


def per_step(cc, run):
    """Stable's worst frame and compile per step (for baseline.json)."""
    st = steps(run); worst = {}
    for t, prev, n2c, comp in series_of(cc):
        for nm in window_steps(t, prev, st):
            w = worst.setdefault(nm, dict(n2c_ms=0.0, compile_ms=0.0))
            w['n2c_ms'] = max(w['n2c_ms'], n2c); w['compile_ms'] = max(w['compile_ms'], comp)
    return worst


def judge(cc, run, base_steps, t):
    """-> (fails, notes): the cc leg's frames and compiles under the rule above. t: thresholds.json "cc"."""
    stall, cms = t.get('stall_ms', 250.0), t.get('compile_ms', 30.0)
    pct, ms = t.get('regress_pct', 25.0) / 100.0, t.get('regress_ms', 50.0)
    bb = (cc or {}).get('backboardd') or {}
    st = steps(run); fails, notes = [], []
    rows = [r for r in series_of(cc) if r[2] > stall or r[3] >= cms]
    if (bb.get('n2c_max', 0.0) > stall or bb.get('compile_max', 0.0) >= cms) and not rows:
        fails.append('backboardd frame %.0f ms / compile %.0f ms with no stall report behind it' % (bb.get('n2c_max', 0.0), bb.get('compile_max', 0.0)))
    for t_s, prev, n2c, comp in rows:
        at = '%02d:%02d:%02d' % (t_s // 3600 % 24, t_s // 60 % 60, t_s % 60)
        names = window_steps(t_s, prev, st)
        if not names:
            fails.append('%s: frame %.0f ms, compile %.0f ms at no step of the walk (no marks)' % (at, n2c, comp)); continue
        if any(is_cc(n) for n in names):
            fails.append('%s Control Centre (%s): frame %.0f ms, compile %.0f ms (strict: %.0f / %.0f)' % (at, ','.join(names), n2c, comp, stall, cms)); continue
        known = [base_steps[n] for n in names if n in (base_steps or {})]
        if not known:
            fails.append('%s %s: frame %.0f ms, compile %.0f ms and no stable baseline for the step' % (at, ','.join(names), n2c, comp)); continue
        bn = max(k['n2c_ms'] for k in known); bc = max(k['compile_ms'] for k in known)
        why = []
        if n2c > stall and bn <= stall: why.append('frame %.0f ms > %.0f where stable had %.0f' % (n2c, stall, bn))
        elif n2c > bn * (1 + pct) and n2c - bn > ms: why.append('frame %.0f ms vs stable %.0f' % (n2c, bn))
        if comp > bc * (1 + pct) and comp - bc > ms: why.append('compile %.0f ms vs stable %.0f' % (comp, bc))
        line = '%s %s: frame %.0f ms (stable %.0f), compile %.0f ms (stable %.0f)' % (at, ','.join(names), n2c, bn, comp, bc)
        (fails if why else notes).append(line + ('' if not why else ': worse than stable: ' + '; '.join(why)))
    return fails, notes


def series_from_log(run):
    """backboardd's report series from the console log a cc run names (marks-cc.txt's first line), over the walk."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import analyze
    log = open(os.path.join(run, 'marks-cc.txt')).readline().split()[1]
    st = steps(run); a, b = st[0][0] - 15, st[-1][1]
    ser = []
    for l in open(log, errors='replace'):
        m = analyze.FRAME.search(l)
        if m and m.group(3) == 'backboardd':
            s = tsec(m.group(1)); s = a + (s - a) % 86400
            if a <= s <= b: ser.append((m.group(1), float(m.group(5)), float(m.group(6))))
    return ser


if __name__ == '__main__' and len(sys.argv) == 3 and sys.argv[1] == 'base':
    run = sys.argv[2]
    cc = json.load(open(os.path.join(run, 'results', 'cc.json')))
    if not (cc.get('backboardd') or {}).get('series'):
        cc.setdefault('backboardd', {})['series'] = series_from_log(run)
    print(json.dumps(dict(sorted(per_step(cc, run).items())), indent=1))
