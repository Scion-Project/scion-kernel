#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
# frame-dist.py MARKS : the frame-time distribution of each traced phase (docs/ios27/PACING.md section 6). MARKS: first line "log <console log>",
# then "HH:MM:SS <phase> start" / "HH:MM:SS <phase> end" lines; each phase starts the kernel's event ring (kern.hakios.sweetfb_trace_go=S)
# with dpu_probe=1 (P carries the DECON frame counter = the refresh count).
# Per phase: motion = runs of presents <= 50 ms apart (>= 6 presents); in motion: frames shown per second (60*frames/refreshes),
# frame intervals in refreshes (1 = 16.7 ms on time, 2 = one missed vsync (>16.7 ms), >=3 = >33.3 ms), share >16.7 / >33.3, worst interval,
# p50/p90 interval ms. Also the whole phase (all presents, idle gaps > 50 ms excluded from the share but worst shown),
# CPU (STARLTE TOP), temps (temp big), FB gaps 5-s histograms.
# STRICT = every interval <= 150 ms (a slow frame counts as a drop, not a pause): the figure to decide on.
import re, sys, statistics as st
def secs(s):
    h, m, x = s.split(':'); return int(h) * 3600 + int(m) * 60 + int(x)
marks = [l.split(' ', 1) for l in open(sys.argv[1]).read().splitlines() if l.strip()]
LOG = marks[0][1].strip(); mk = {}
for t, n in marks[1:]: mk.setdefault(n.strip(), secs(t))
log = open(LOG, errors='replace').read().splitlines()
phases = [n[:-6] for n in mk if n.endswith(' start')]
dumps = []
i = 0
while i < len(log):
    l = log[i]
    if 'FBT: first event at mach_absolute_time' in l:
        t0 = secs(l[:8]); ev = []; j = i + 1
        while j < len(log) and 'FBT: done' not in log[j]:
            if 'FBT:' in log[j]:
                for x in re.finditer(r' (\d+)([A-Z])(\d+)', log[j].split('FBT:', 1)[1]): ev.append((int(x.group(1)) / 1000.0, x.group(2), int(x.group(3))))
            j += 1
        dumps.append((t0, sorted(ev))); i = j
    i += 1
def q(xs, f='%.1f'):
    if not xs: return '-'
    xs = sorted(xs); n = len(xs)
    return ('p50 ' + f + ' p90 ' + f + ' max ' + f) % (xs[n // 2], xs[min(n - 1, 9 * n // 10)], xs[-1])
out = {}; strict = {}
for ph in phases:
    a, b = mk[ph + ' start'], mk.get(ph + ' end', 10**9)
    # the dump printed after the phase (started at its start)
    d = [ev for t0, ev in dumps if a <= t0 <= b + 70]
    tops = []; temps = []; gaps = [0] * 5
    for l in log:
        try: t = secs(l[:8])
        except Exception: continue
        if not (a + 2 <= t <= b): continue
        m = re.search(r'STARLTE TOP \(10 s, all (\d+)%\): (.*)', l)
        if m: tops.append(m.group(1) + '%: ' + ' '.join(m.group(2).split()[:10]))
        m = re.search(r'temp big (\d+\.\d) lit (\d+\.\d)', l)
        if m: temps.append(float(m.group(1)))
        m = re.search(r'FB gaps: 1:(\d+) 2:(\d+) 3:(\d+) 4-6:(\d+) 7\+:(\d+)', l)
        if m: gaps = [x + int(y) for x, y in zip(gaps, m.groups())]
    print('== %s (%s-%s)' % (ph, marks[[n.strip() for t, n in marks].index(ph + ' start')][0], ''))
    if not d: print('  no FBT dump'); 
    else:
        ev = d[0]; P = [(t, c) for t, w, c in ev if w == 'P']
        runs = []; cur = [P[0]] if P else []
        for x, y in zip(P, P[1:]):
            if y[0] - x[0] <= 50: cur.append(y)
            else:
                if len(cur) >= 6: runs.append(cur)
                cur = [y]
        if len(cur) >= 6: runs.append(cur)
        iv = [(y[0] - x[0], y[1] - x[1]) for r in runs for x, y in zip(r, r[1:])]
        refr = [r for ms, r in iv if 0 < r < 1000]
        if not refr:  # no DECON counter: use ms
            refr = [max(1, round(ms / 16.667)) for ms, r in iv]
        ms = [m for m, r in iv]
        mot = sum(r[-1][0] - r[0][0] for r in runs)
        n = len(refr)
        if n:
            h = {}
            for r in refr: h[r] = h.get(r, 0) + 1
            print('  motion: %d runs %.1f s, %d frames, %.1f frames shown/s (60*frames/refreshes), %.1f by ms' % (len(runs), mot / 1000, n, 60.0 * n / sum(refr), 1000.0 * n / mot))
            print('  intervals in refreshes: ' + ' '.join('%d:%d' % (k, h[k]) for k in sorted(h)))
            print('  >16.7 ms (missed >=1 vsync): %.0f%%   >33.3 ms (>=3 refreshes): %.0f%%   worst %.1f ms (%d refr)   ms %s' % (
                100.0 * sum(1 for r in refr if r >= 2) / n, 100.0 * sum(1 for r in refr if r >= 3) / n, max(ms), max(refr), q(ms)))
            out[ph] = (60.0 * n / sum(refr), 100.0 * sum(1 for r in refr if r >= 2) / n, 100.0 * sum(1 for r in refr if r >= 3) / n, max(ms))
        allP = [t for t, c in P]; allg = [y - x for x, y in zip(allP, allP[1:])]
        # strict: every interval <= 150 ms (a slow frame counts as a drop, not as a pause); refreshes from DECON counter
        ac = [(y[0] - x[0], y[1] - x[1]) for x, y in zip(P, P[1:]) if y[0] - x[0] <= 150]
        ar = [r if 0 <= r < 1000 else max(1, round(m / 16.667)) for m, r in ac]
        ar0 = sum(1 for r in ar if r == 0); ar = [r for r in ar if r > 0]
        if ar:
            print('  STRICT (all gaps <=150 ms): %d frames, %.1f shown/s, >16.7 %.0f%% >33.3 %.0f%% >50 %.0f%%, worst %.0f ms, replaced-unshown %d' % (len(ar), 60.0 * len(ar) / sum(ar),
                100.0 * sum(1 for r in ar if r >= 2) / len(ar), 100.0 * sum(1 for r in ar if r >= 3) / len(ar), 100.0 * sum(1 for r in ar if r >= 4) / len(ar), max(m for m, r in ac), ar0))
            strict[ph] = (60.0 * len(ar) / sum(ar), 100.0 * sum(1 for r in ar if r >= 2) / len(ar), 100.0 * sum(1 for r in ar if r >= 3) / len(ar), max(m for m, r in ac))
        print('  whole dump: %d presents, worst gap %.0f ms; gaps >100 ms: %d' % (len(P), max(allg) if allg else 0, sum(1 for g in allg if g > 100)))
    if sum(gaps): print('  FB gaps (5-s lines): 1:%d 2:%d 3:%d 4-6:%d 7+:%d' % tuple(gaps))
    if temps: print('  temp big max %.1f' % max(temps))
    for t in tops[:3]: print('  TOP ' + t[:200])
print('SUMMARY ' + ' | '.join('%s %.1f fps >16.7 %.0f%% >33.3 %.0f%% worst %.0f' % (k, *v) for k, v in out.items()))
print('STRICT  ' + ' | '.join('%s %.1f fps >16.7 %.0f%% >33.3 %.0f%% worst %.0f' % (k, *v) for k, v in strict.items()))
