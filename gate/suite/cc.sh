#!/bin/bash
# gate suite/cc.sh [HOME_CYCLES LOCK_CYCLES]: the render server must never stall on a surface the user opens
# (ccfreeze-1217: the first Control Centre open on a fresh root froze the screen for 4-12 s while backboardd compiled
# about 16 Liquid Glass pipelines, ~1 s each, on its render thread: its warm shader cache never covered them).
# Runs right after boot, while every shader cache is as the root shipped it:
#   1. suite/walk.sh (every Liquid Glass surface, dark and light: the walk the warm cache is built from);
#   2. Control Centre opened and closed HOME_CYCLES times from Home and LOCK_CYCLES times from the lock screen;
#   3. three shots: Home, Control Centre open, Home again (Control Centre drawn, not black or blown out, and gone again).
# Judged from mali-metal's 10-second reporters (py/analyze.py stalls): backboardd's longest frame (new to commit) and
# its render thread's longest pipeline making (a cache miss compiles there). A hang is detected, not waited on: a
# watchdog stops the suite (RUN/STOP, which every step checks) when the console is silent for HANG_S seconds or
# backboardd reports no frame for FRAMES_S seconds while the walk drives the screen, and records why in
# results/cc-hang.txt. -> results/cc.json (report.py judges it against thresholds.json "cc").
. "$GATE/lib/common.sh"; NH=${1:-20}; NL=${2:-10}; M=$RUN/marks-cc.txt; echo "log $L" > $M
HANG_S=${HANG_S:-25}; FRAMES_S=${FRAMES_S:-45}; mkdir -p $RUN/results; rm -f $RUN/results/cc-hang.txt $RUN/cc-done $RUN/cc-shots
a=$(( $(lnow)+1 )); t0=$(date +%s)
kt() { local c; for c in $(pgrep -P $1); do kt $c; done; kill $1 2>/dev/null; }
( last=$(wc -c < $L); quiet=0; nofr=0
  while [ ! -e $RUN/cc-done ]; do sleep 5; now=$(wc -c < $L)
   [ "$now" = "$last" ] && quiet=$((quiet+5)) || quiet=0; last=$now
   tail -c 400000 $L | grep -a -q "backboardd\]: mali-metal: frame timing" && fr=$(tail -c 400000 $L | grep -a "backboardd\]: mali-metal: frame timing" | tail -1 | cut -c1-8) || fr=
   if [ -n "$fr" ] && [ "$fr" != "${lastfr:-}" ]; then nofr=0; lastfr=$fr; else nofr=$((nofr+5)); fi
   if [ $quiet -ge $HANG_S ]; then echo "console silent ${quiet}s at $(date -u +%T)" > $RUN/results/cc-hang.txt; touch $RUN/STOP; break; fi
   { [ -e $RUN/cc-shots ] || [ -e $RUN/.still ]; } && nofr=0   # the shots (and the gesture guard's) hold a still screen (and the reader off the tty) on purpose
   if [ $nofr -ge $FRAMES_S ]; then echo "backboardd reported no frame for ${nofr}s at $(date -u +%T)" > $RUN/results/cc-hang.txt; touch $RUN/STOP; break; fi
  done ) & WD=$!
rm -f $RUN/results/walk-recording.txt
( ( M=$RUN/marks-walk.txt bash $GATE/suite/walk.sh 1 )
  if [ ! -e $RUN/STOP ]; then mk "cc cycles home $NH lock $NL"
   for i in $(seq 1 $NH); do alive; Cs "touch 910 10 910 450 300" 2.5; Cs "touch 750 720" 1.5; done
   # on the lock screen only named gestures (lib/common.sh lockgest); Control Centre closed with Home, not a tap in it
   for i in $(seq 1 $NL); do alive; Cs "button lock" 2; Cs "button lock" 2; lockgest cc-pull-topright 2.5; Cs "button menu" 1.5; Cs "button home" 2.5; done
   touch $RUN/cc-shots; home; sleep 3; screenok cc-home; Cs "touch 910 10 910 450 300" 3; shot cc-open; Cs "touch 750 720" 3; shot cc-closed
  fi ) > $RUN/walk.out 2>&1 & DR=$!
# the driver never holds the gate: on the watchdog's STOP (or after CC_MAX_S) it is given 15 s to see STOP, then killed
t1=$(date +%s); while kill -0 $DR 2>/dev/null; do sleep 5
 if [ -e $RUN/STOP ] || [ -e $RUN/LOCKSCREEN ] || [ $(( $(date +%s) - t1 )) -gt ${CC_MAX_S:-2400} ]; then
  if [ -e $RUN/LOCKSCREEN ]; then echo "LOCK-SCREEN-STOP (gesture guard): $(head -1 $RUN/LOCKSCREEN)" > $RUN/results/cc-hang.txt
  elif [ ! -e $RUN/STOP ]; then echo "the walk took over ${CC_MAX_S:-2400}s at $(date -u +%T)" > $RUN/results/cc-hang.txt; fi
  sleep 15; kt $DR; break; fi; done; wait $DR 2>/dev/null
rm -f $RUN/cc-shots; touch $RUN/cc-done; kill $WD 2>/dev/null; wait $WD 2>/dev/null; b=$(lnow)
hang=$(cat $RUN/results/cc-hang.txt 2>/dev/null); rec=$(tr '\n' ';' < $RUN/results/walk-recording.txt 2>/dev/null); [ -n "$hang" ] && { mk "CC-HANG $hang"; rm -f $RUN/STOP; }
steps=$(grep -c " walk " $RUN/marks-walk.txt 2>/dev/null || echo 0)
python3 - "$L" $a $b "$RUN" "$hang" $steps $NH $NL $(( $(date +%s) - t0 )) "$rec" <<'PY'
import json, os, sys
sys.path.insert(0, os.path.join(os.environ['GATE'], 'py')); import analyze, img
log, a, b, run, hang, steps, nh, nl, secs, rec = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], sys.argv[5], int(sys.argv[6]), int(sys.argv[7]), int(sys.argv[8]), int(sys.argv[9]), sys.argv[10]
th = json.load(open(os.path.join(os.environ['GATE'], 'thresholds.json'))).get('cc', {})
st = analyze.stalls(analyze.lines(log, a, b), th.get('stall_ms', 250.0), th.get('compile_ms', 30.0))
bb = st.get('backboardd', {})
sh = {}
p = lambda n: os.path.join(run, 'shots', n + '.png')
if all(os.path.exists(p(n)) for n in ('cc-home', 'cc-open', 'cc-closed')):
    h, o, c = img.load(p('cc-home')), img.load(p('cc-open')), img.load(p('cc-closed'))
    mo = img.metrics(o)
    sh = dict(open_vs_home_layout=round(img.layout(o, h), 3), closed_vs_home_layout=round(img.layout(c, h), 3),
              open_black=round(max(r['black'] for r in mo.values()), 3), open_clip=round(max(r['clip'] for r in mo.values()), 3))
json.dump(dict(hang=hang or None, recording=rec or None, walk_steps=steps, home_cycles=nh, lock_cycles=nl, seconds=secs, backboardd=bb,
               others={k: dict(n2c_max=v['n2c_max'], compile_max=v['compile_max'], stalls=len(v['stalls'])) for k, v in st.items() if k != 'backboardd'},
               shots=sh), open(os.path.join(run, 'results', 'cc.json'), 'w'), indent=1)
PY
python3 -c "import json; d=json.load(open('$RUN/results/cc.json')); b=d['backboardd']; print('cc: hang %s; steps %d; backboardd frame max %.1f ms, render-thread compile max %.1f ms, stalls %d, compile gaps %d; shots %s' % (d['hang'], d['walk_steps'], b.get('n2c_max',0), b.get('compile_max',0), len(b.get('stalls',[])), len(b.get('compiles',[])), d['shots']))"
