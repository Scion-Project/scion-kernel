#!/usr/bin/env python3
"""gate py/shotjudge.py RUN REFDIR [--make PHASE]: judge a run's home/lock/settings shots against the phone's references.

The stock wallpaper is drawn by time of day: the phone keeps real local time, so a Home or lock shot at night is a
different picture from a midday one (17 Dec: S1/T30 refs shot 12:36-14:23 PST; T30 itself, the build those refs passed,
shot 20:04 PST gave status r 175 vs 223, ssim 0.84). References are therefore kept per phase, REFDIR/<phase>/{home,lock,
settings}.png (day, night, ...; pictures in REFDIR itself count as phase "day"). All three shots are judged against the
one phase whose Home picture matches best (SSIM), and the phase, both scores and the phone's clock go into shots.json,
so a report says which set it used. A real regression still has to match some phase's set within every threshold
(colour means, saturation, clipping, black share, SSIM) to pass; best-of-phases only removes the clock from the verdict.
With --make PHASE the run's shots become that phase's references (bootstrap; list them in baseline/refs/README.md).
"""
import json, os, shutil, sys
run, ref = sys.argv[1], sys.argv[2]
make = sys.argv[sys.argv.index('--make') + 1] if '--make' in sys.argv else None
gate = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(gate, 'py')); import img
th = json.load(open(os.path.join(gate, 'thresholds.json')))['shots']
S = ('home', 'lock', 'settings')
pic = {s: os.path.join(run, 'shots', s + '.png') for s in S}
if make:
    d = os.path.join(ref, make); os.makedirs(d, exist_ok=True)
    for s in S:
        if os.path.exists(pic[s]): shutil.copy(pic[s], os.path.join(d, s + '.png'))
phases = {}
if any(os.path.exists(os.path.join(ref, s + '.png')) for s in S) and not os.path.isdir(os.path.join(ref, 'day')): phases['day'] = ref
for p in sorted(os.listdir(ref)) if os.path.isdir(ref) else []:
    if os.path.isdir(os.path.join(ref, p)) and p not in phases: phases[p] = os.path.join(ref, p)
score = {}
for p, d in phases.items():
    rp = os.path.join(d, 'home.png')
    if os.path.exists(pic['home']) and os.path.exists(rp): score[p] = img.compare(pic['home'], rp, th['home'])['ssim']
best = max(score, key=score.get) if score else next(iter(phases), None)
clock = ''
cf = os.path.join(run, 'results', 'phone-clock.txt')
if os.path.exists(cf): clock = open(cf).read().strip()
out = {}
if best:
    for s in S:
        rp = os.path.join(phases[best], s + '.png')
        if os.path.exists(pic[s]) and os.path.exists(rp):
            out[s] = img.compare(pic[s], rp, th[s]); out[s]['phase'] = best
out['_phase'] = dict(used=best, home_ssim=score, phone_clock=clock)
json.dump(out, open(os.path.join(run, 'results', 'shots.json'), 'w'), indent=1)
print('phase %s (home ssim %s) phone clock %s' % (best, ', '.join('%s %.3f' % kv for kv in score.items()), clock or '?'))
for s in S:
    if s in out: print(s, 'ok' if out[s]['ok'] else 'FAIL', '%.3f' % out[s]['ssim'], '; '.join(out[s]['fails']))
