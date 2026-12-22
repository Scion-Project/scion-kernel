#!/usr/bin/env python3
"""gate py/drift.py: does the lock suite's last cycle look like its first? (the lock/unlock colour drift check, 17 Dec)

suite/lock.sh takes a snapshot before cycle 1 (c0) and after its last cycle (cN): a Home shot, a lock-screen shot (after
a lock and one wake press, before any swipe), the phone's clock, and kern.hakios.panel_state (the panel's registers read
back with nothing sent first; drivers/display/panel/s6e3ha8/hakios.s6e3ha8_state.h) taken right after setting the brightness
to a fixed level. Owner's report 17 Dec: "every time I lock and unlock, the wallpaper colours get more blown out".

  drift.py RUNDIR A B   -> JSON {ok, detail, inconclusive?, shots{}, panel{}} for snapshot A (c0) against B (cN)

Panel: both lines present; each AS-SENT with CA, B1 and DF "ok" (the panel holds what the driver last sent); 0A, DE
and DD the same; at the same level the hash over every byte read is the same (a colour block mode change, a gamma row
or any register that moved). Pictures (framebuffer, so the panel's own drift shows only in the readback): the lock
screen and Home of cN against c0, per band, mean R/G/B, saturation and highlight clip within thresholds.json
lockdrift. The wallpaper follows the clock: a picture FAIL when c0 and cN are not in one measured phase window is
INCONCLUSIVE (the panel half is still judged; a panel FAIL is a FAIL).
"""
import json, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import img, phase

G = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PANEL_RE = re.compile(r'level (-?\d+) 0A ([0-9a-f]{2}) CA (\S+) B1 ([0-9a-f]{4} ok|[0-9a-f]{4} DIFF\(sent [0-9a-f]{4}\)|NOT-READ) '
                      r'DF (ok|found [0-9a-f]{8}|DIFF@\d+ \S+|NOT-READ) DE ([0-9a-f]{8}) DD ([0-9a-f]{8}) hash ([0-9a-f]{8}) (AS-SENT|NOT-AS-SENT)')


def parse_panel(line):
    m = PANEL_RE.search(line or '')
    if not m: return None
    k = ('level', '0A', 'CA', 'B1', 'DF', 'DE', 'DD', 'hash', 'as_sent')
    d = dict(zip(k, m.groups())); d['level'] = int(d['level']); return d


def panel(a, b):
    """-> (ok, detail) for two kern.hakios.panel_state lines (c0, cN)."""
    pa, pb = parse_panel(a), parse_panel(b)
    if pa is None or pb is None:
        return False, 'panel readback MISSING (%s): kern.hakios.panel_state not read' % ('c0' if pa is None else 'cN')
    bad = []
    for tag, p in (('c0', pa), ('cN', pb)):
        if p['as_sent'] != 'AS-SENT': bad.append('%s NOT-AS-SENT' % tag)
        for r in ('CA', 'DF'):
            if p[r] != 'ok': bad.append('%s %s %s' % (tag, r, p[r]))
        if not p['B1'].endswith(' ok'): bad.append('%s B1 %s' % (tag, p['B1']))
    for r in ('0A', 'DE', 'DD'):
        if pa[r] != pb[r]: bad.append('%s %s -> %s' % (r, pa[r], pb[r]))
    same = pa['level'] == pb['level']
    if same and pa['hash'] != pb['hash']: bad.append('hash %s -> %s at level %d' % (pa['hash'], pb['hash'], pa['level']))
    tail = ('hash %s both' % pa['hash']) if same else ('levels %d/%d: hash not compared' % (pa['level'], pb['level']))
    return not bad, ('panel: ' + '; '.join(bad)) if bad else 'panel readback cN = c0 (%s, AS-SENT)' % tail


def picture(pa, pb, t):
    """-> list of fails for picture B (cN) against picture A (c0)."""
    ma, mb = img.metrics(img.load(pa)), img.metrics(img.load(pb)); fails = []
    for reg in t['regions']:
        a, b = ma[reg], mb[reg]
        for c in 'rgb':
            d = b[c] - a[c]
            if abs(d) > t['mean_delta']: fails.append('%s mean %s %+.1f' % (reg, c, d))
        if abs(b['sat'] - a['sat']) > t['sat_delta']: fails.append('%s sat %+.3f' % (reg, b['sat'] - a['sat']))
        if b['clip'] - a['clip'] > t['clip_rise']: fails.append('%s clip %.3f -> %.3f' % (reg, a['clip'], b['clip']))
    return fails


def judge(run, a='c0', b='cN', th=None):
    th = th or json.load(open(os.path.join(G, 'thresholds.json')))
    t = th['lockdrift']; R = os.path.join(run, 'results'); S = os.path.join(run, 'shots')
    rd = lambda n: open(os.path.join(R, n)).read().strip() if os.path.exists(os.path.join(R, n)) else ''
    pok, pdet = panel(rd('panelstate-%s.txt' % a), rd('panelstate-%s.txt' % b))
    shots, sfails, missing = {}, [], []
    for s in ('lock', 'home'):
        pick = lambda tag: next((os.path.join(S, 'drift-%s-%s%s' % (s, tag, e)) for e in ('.png', '.ppm')
                                 if os.path.exists(os.path.join(S, 'drift-%s-%s%s' % (s, tag, e)))), None)
        fa, fb = pick(a), pick(b)
        if not fa or not fb: missing.append(s); continue
        f = picture(fa, fb, t[s]); shots[s] = f; sfails += ['%s: %s' % (s, x) for x in f]
    pa_, pb_ = phase.phase_of(rd('clock-%s.txt' % a), th['shot_phases']), phase.phase_of(rd('clock-%s.txt' % b), th['shot_phases'])
    one_phase = pa_[0] is not None and pa_[0] == pb_[0]
    res = dict(panel=dict(ok=pok, detail=pdet, c0=rd('panelstate-%s.txt' % a), cN=rd('panelstate-%s.txt' % b)), shots=shots)
    if missing:
        res.update(ok=False, detail='%s; pictures MISSING: %s' % (pdet, ', '.join(missing))); return res
    sdet = ('pictures cN = c0 (lock, Home)' if not sfails else 'pictures: ' + '; '.join(sfails))
    if not pok:
        res.update(ok=False, detail='%s; %s' % (pdet, sdet))
    elif sfails and not one_phase:
        res.update(ok=None, inconclusive=True, detail='INCONCLUSIVE: %s, but c0 and cN are not in one wallpaper phase (%s / %s); %s' % (
            sdet, pa_[0] or pa_[1], pb_[0] or pb_[1], pdet))
    else:
        res.update(ok=not sfails, detail='%s; %s' % (pdet, sdet))
    return res


if __name__ == '__main__':
    if len(sys.argv) < 2: sys.exit(__doc__)
    r = judge(sys.argv[1], *(sys.argv[2:4] or ()))
    print(json.dumps(r, indent=1))
