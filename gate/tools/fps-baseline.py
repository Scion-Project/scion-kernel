#!/usr/bin/env python3
"""gate tools/fps-baseline.py PHONE IMAGE RUNDIR... [--write]: the fps reference of PHONE from several gate fps legs
(suite/fps.sh, results/fps.json) on the stable IMAGE. Per gesture: fps and gt33 = the mean of the per-run values (each one
what a gate run would score), spread and gt33_spread = their sample standard deviation (n-1), i.e. the RUN-TO-RUN spread a
candidate's run is subject to. report.py then allows max(fps_drop_min, fps_drop_spread x spread) (thresholds.json, unchanged).
Prints the table; --write puts it into baseline/baseline.json fps_by_phone[PHONE]."""
import json, os, statistics, sys
G = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
a = [x for x in sys.argv[1:] if x != '--write']; phone, image, runs = a[0], a[1], a[2:]
if len(runs) < 2: sys.exit('need >= 2 runs for a run-to-run spread')
res = [(os.path.basename(r.rstrip('/')), json.load(open(os.path.join(r, 'results', 'fps.json')))) for r in runs]
out = {}
for g in ('flicks', 'settings', 'openclose', 'switcher'):
    f = [round(v[g]['fps'], 2) for _, v in res]; t = [round(v[g]['gt33'], 2) for _, v in res]
    out[g] = dict(fps=round(statistics.mean(f), 2), spread=round(statistics.stdev(f), 2), gt33=round(statistics.mean(t), 2),
                  gt33_spread=round(statistics.stdev(t), 2), runs=f, gt33_runs=t, image=image, run=' '.join(n for n, _ in res))
    print('%-10s fps %s -> mean %.2f sd %.2f | >33.3 ms %s -> mean %.2f sd %.2f' % (g, f, out[g]['fps'], out[g]['spread'], t, out[g]['gt33'], out[g]['gt33_spread']))
if '--write' in sys.argv:
    p = os.path.join(G, 'baseline', 'baseline.json'); b = json.load(open(p))
    b.setdefault('fps_by_phone', {})[phone] = out; json.dump(b, open(p, 'w'), indent=1); open(p, 'a').write('\n'); print('written', p)
