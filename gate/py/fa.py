#!/usr/bin/env python3
# gate copy of the agents' fa.py (phone1-fps-1209 -> phone2-migrate-1211), unchanged in method: per capture and pooled per
# gesture, from the FBT ring dumps (P = present shown): motion = runs of presents <= 50 ms apart, >= 6 events (PACING
# rule); fps = intervals/elapsed; share > 16.7 / > 33.3 ms; p50 / p95 / max; refresh buckets round(ms/16.667);
# STRICT = all intervals <= 150 ms in the capture.  fa.py MARKS -> prints, and writes fa-summary-<tag>.json in the cwd.
# Frames SHOWN, not frames presented: when P carries the DECON's frame counter (dpu_probe=1, every S9 boot), a present whose
# next present reads the same counter was flipped over before any refresh took it (the panel never showed it), so it is
# dropped and the interval runs from the shown frame before it, in refreshes (counter difference x 16.667 ms). Without the
# counter (P0) the present times are used as before. 'replaced' counts the dropped ones.
import re, sys, json
def secs(s):
    h, m, x = s.split(':'); return int(h) * 3600 + int(m) * 60 + int(x)
def pct(xs, p):
    xs = sorted(xs); return xs[min(len(xs) - 1, int(p * len(xs)))] if xs else float('nan')
def stats(iv, el):
    n = len(iv)
    if not n: return None
    r = [max(1, round(x / 16.667)) for x in iv]
    return dict(n=n, fps=1000.0 * n / el if el else 0, fpsr=60.0 * n / sum(r), gt16=100.0 * sum(x > 16.7 for x in iv) / n,
                gt33=100.0 * sum(x > 33.3 for x in iv) / n, p50=pct(iv, .5), p95=pct(iv, .95), mx=max(iv),
                b1=sum(x == 1 for x in r), b2=sum(x == 2 for x in r), b3=sum(x >= 3 for x in r))
REFRESH_MS = 1000.0 / 60
def shown(ev):
    # the presents that reached the panel, as times: with the DECON counter, one per refresh it changed in
    pc = [(t, c) for t, w, c in ev if w == 'P']
    if not pc or any(c == 0 for t, c in pc): return [t for t, c in pc]
    keep = [(t, c) for i, (t, c) in enumerate(pc) if i + 1 == len(pc) or pc[i + 1][1] != c]
    if not keep: return []
    t0, c0 = keep[0]
    return [t0 + (c - c0) * REFRESH_MS for t, c in keep]   # on the refresh grid: intervals are whole refreshes
allres = {}
for mf in sys.argv[1:]:
    tag = re.sub(r'.*marks-|\.txt', '', mf)
    marks = [l.split(' ', 1) for l in open(mf).read().splitlines() if l.strip()]
    LOG = marks[0][1].strip()
    caps = []; temp = None
    for t, n in marks[1:]:
        n = n.strip()
        if n.startswith('temp '): temp = n[5:]
        elif n.endswith(' start'): caps.append([n[:-6], secs(t), None, temp])
        elif n.endswith(' end') and caps and caps[-1][0] == n[:-4]: caps[-1][2] = secs(t)
    log = open(LOG, errors='replace').read().splitlines()
    dumps = []; i = 0
    while i < len(log):
        if 'FBT: first event at mach_absolute_time' in log[i]:
            t0 = secs(log[i][:8]); ev = []; j = i + 1
            while j < len(log) and 'FBT: done' not in log[j]:
                if 'FBT:' in log[j]:
                    for x in re.finditer(r' (\d+)([A-Z])(\d+)', log[j].split('FBT:', 1)[1]): ev.append((int(x.group(1)) / 1000.0, x.group(2), int(x.group(3))))
                j += 1
            dumps.append((t0, sorted(ev))); i = j
        i += 1
    res = {}
    for name, a, b, temp in caps:
        if b is None: continue
        g = name.split('-r')[0]
        d = [ev for t0, ev in dumps if a - 1 <= t0 <= b + 40]
        rec = dict(cap=name, start=a, temp=temp)
        if d:
            P = shown(d[0]); rec['replaced'] = sum(1 for t, w, c in d[0] if w == 'P') - len(P)
            runs = []; cur = P[:1]
            for x, y in zip(P, P[1:]):
                if y - x <= 50.01: cur.append(y)   # (3 refreshes on the grid is 50.000x)
                else:
                    if len(cur) >= 6: runs.append(cur)
                    cur = [y]
            if len(cur) >= 6: runs.append(cur)
            iv = [y - x for r in runs for x, y in zip(r, r[1:])]; el = sum(r[-1] - r[0] for r in runs)
            rec['motion'] = stats(iv, el); rec['iv'] = iv; rec['el'] = el
            si = [y - x for x, y in zip(P, P[1:]) if 0 < y - x <= 150]
            rec['strict'] = stats(si, sum(si)); rec['siv'] = si
        res.setdefault(g, []).append(rec)
    print('#### %s  (%s)' % (tag, LOG))
    for g, recs in res.items():
        for rc in recs:
            m = rc.get('motion'); s = rc.get('strict')
            ln = '  %-13s temp %-5s ' % (rc['cap'], rc['temp'])
            if m: ln += 'MOTION n %3d %.1f fps (%.1f by refr) >16.7 %.1f%% >33.3 %.1f%% p50 %.1f p95 %.1f max %.1f | 1:%d 2:%d 3+:%d' % (m['n'], m['fps'], m['fpsr'], m['gt16'], m['gt33'], m['p50'], m['p95'], m['mx'], m['b1'], m['b2'], m['b3'])
            else: ln += 'no motion'
            if s: ln += ' | STRICT n %d %.1f fps >33.3 %.1f%% max %.0f' % (s['n'], s['fps'], s['gt33'], s['mx'])
            if rc.get('replaced'): ln += ' | replaced %d' % rc['replaced']
            print(ln)
        iv = [x for rc in recs for x in rc.get('iv', [])]; el = sum(rc.get('el', 0) for rc in recs)
        m = stats(iv, el); si = [x for rc in recs for x in rc.get('siv', [])]; s = stats(si, sum(si))
        if m:
            print('  POOLED %-8s n %d %.2f fps (%.1f by refr) >16.7 %.1f%% >33.3 %.1f%% p50 %.1f p95 %.1f max %.1f | 1:%d 2:%d 3+:%d | STRICT %.1f fps >33.3 %.1f%% max %.0f' % (
                g, m['n'], m['fps'], m['fpsr'], m['gt16'], m['gt33'], m['p50'], m['p95'], m['mx'], m['b1'], m['b2'], m['b3'], s['fps'] if s else 0, s['gt33'] if s else 0, s['mx'] if s else 0))
            allres.setdefault(tag, {})[g] = dict(m, strict=s, temps=[rc['temp'] for rc in recs], replaced=sum(rc.get('replaced', 0) for rc in recs),
                                                  per=[(rc['cap'], rc['motion']['fps'] if rc.get('motion') else None) for rc in recs])
json.dump(allres, open('fa-summary-%s.json' % '-'.join(re.sub(r'.*marks-|\.txt', '', x) for x in sys.argv[1:]), 'w'), indent=1, default=str)
