#!/usr/bin/env python3
"""gate py/shotjudge.py RUN REFDIR [--make PHASE]: judge a run's home/lock/settings shots against the phone's references.

The stock wallpaper is drawn by time of day: the phone keeps real local time, so a Home or lock shot at night is a
different picture from a midday one (17 Dec: S1/T30 refs shot 12:36-14:23 PST; T30 itself, the build those refs passed,
shot 20:04 PST gave status r 175 vs 223, ssim 0.84). References are therefore kept per phase, REFDIR/<phase>/{home,lock,
settings}.png (day, night, ...; pictures in REFDIR itself count as phase "day"). The phase comes from the phone's own
clock, recorded with the shots (results/phone-clock.txt), through thresholds.json shot_phases; all three shots are judged
against that phase's set only, so a colour regression cannot pass by resembling another phase. The best-matching phase
is recorded as a diagnostic, never used. A clock outside every window or within shot_phases._guard_min minutes of a
window edge (phase changes unmeasured) leaves the shots INCONCLUSIVE (py/phase.py; the run cannot PASS, re-shoot inside
a window); no clock or no refs for the phase leaves them MISSING (the run fails).
With --make PHASE the run's shots become that phase's references (bootstrap; list them in baseline/refs/README.md).
"""
import json, os, re, shutil, sys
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
best = max(score, key=score.get) if score else None      # diagnostic only: never picks the refs
clock = ''
cf = os.path.join(run, 'results', 'phone-clock.txt')
if os.path.exists(cf): clock = open(cf).read().strip()
import phase as ph
sp = json.load(open(os.path.join(gate, 'thresholds.json'))).get('shot_phases', {})
phase, why = ph.phase_of(clock, sp)
if phase and phase not in phases: why = 'no %s refs for this phone (make them: MAKE_REFS=1 REF_PHASE=%s on the stable image)' % (phase, phase)
out = {}
if not why:
    for s in S:
        rp = os.path.join(phases[phase], s + '.png')
        if os.path.exists(pic[s]) and os.path.exists(rp):
            out[s] = img.compare(pic[s], rp, th[s]); out[s]['phase'] = phase
inc = bool(why and why.startswith('INCONCLUSIVE'))
out['_phase'] = dict(used=None if why else phase, by_clock=clock, missing_reason=None if inc else why, inconclusive=why if inc else None, best_match=best, home_ssim=score)
json.dump(out, open(os.path.join(run, 'results', 'shots.json'), 'w'), indent=1)
print('phase %s by clock %s%s; best match %s (home ssim %s)' % (phase, clock or '?', (' -- ' + why) if why else '', best, ', '.join('%s %.3f' % kv for kv in score.items())))
for s in S:
    if s in out: print(s, 'ok' if out[s]['ok'] else 'FAIL', '%.3f' % out[s]['ssim'], '; '.join(out[s]['fails']))
