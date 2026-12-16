#!/bin/bash
# gate suite/shots.sh: three pictures in a fixed state, each compared with the phone's reference (baseline/refs/PHONE/)
# by img.py (per-region colour mean, saturation, highlight clipping, black share; SSIM): Home page 1; the lock screen
# (clock and poster, after a lock and one wake press, before any swipe); Settings at the top of its root list.
# With MAKE_REFS=1 the pictures become the references instead (bootstrap; record the image in baseline/IMAGE.md).
. "$GATE/lib/common.sh"; REF=${REFDIR:-$GATE/baseline/refs/$PHONE}; mkdir -p $REF
home; sleep 5; shot home
Cs "button lock" 5; Cs "button lock" 3; shot lock; Cs "button home" 3; home
Cs "touch 848 600" 4; Cs "$WP_BACK" 2; Cs "$WP_BACK" 2; Cs "touch 500 300 500 900 100" 1.5; Cs "touch 500 300 500 900 100" 2; shot settings; home
python3 - $RUN $REF $GATE ${MAKE_REFS:-0} <<'PY'
import json, os, shutil, sys
run, ref, gate, make = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4] == '1'
sys.path.insert(0, os.path.join(gate, 'py')); import img
th = json.load(open(os.path.join(gate, 'thresholds.json')))['shots']; out = {}
for s in ('home', 'lock', 'settings'):
    pic = os.path.join(run, 'shots', s + '.png'); rp = os.path.join(ref, s + '.png')
    if not os.path.exists(pic): continue
    if make: shutil.copy(pic, rp)
    if os.path.exists(rp): out[s] = img.compare(pic, rp, th[s])
json.dump(out, open(os.path.join(run, 'results', 'shots.json'), 'w'), indent=1)
for s, r in out.items(): print(s, 'ok' if r['ok'] else 'FAIL', '%.3f' % r['ssim'], '; '.join(r['fails']))
PY
