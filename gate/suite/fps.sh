#!/bin/bash
# gate suite/fps.sh ROUNDS: the 4 fps rounds of fa.sh (agents' p2-testtrain/gpufault method): ROUNDS x (flicks, Settings
# scroll, app open/close), then ROUNDS x app switcher; each capture is the kernel's FBT ring (sysctl
# kern.hakios.sweetfb_trace_go=14) read by py/fa.py. Before each flicks/switcher round a picture must show Home page 1
# (img.py layout vs this run's Home shot >= 0.6), and backboardd's pid must not change (a new pid = it crashed: stop).
# Cooling to < 52 C before each round. -> results/fps.json {gesture: pooled fps, gt33, per-round}.
. "$GATE/lib/common.sh"; R=$1; M=$RUN/marks-fps.txt; echo "log $L" > $M
# "is this Home": the icons/widgets layout (edge-map correlation), not the pixel difference, so a dynamic wallpaper that
# darkens over the run (p1-T31-full: diff 48.5 across midnight) still counts as Home. Home 0.83-0.99, Today/page 2/apps <= 0.31.
# lib/common.sh screenok does it (img.py screen, Home at >= 0.6 against this run's Home shot and the refs) and feeds the
# gesture guard; the lock screen is a hard stop there. Not Home: Home twice and once more (no tap: the guard sends no
# gesture to a screen it has not seen unlocked).
ishome() { screenok $1; }
hc() { ishome fps-chk-$1 || { mk "not home: home"; home; ishome fps-chk2-$1 || { mk "NOT HOME: stop"; echo NOT-HOME; exit 5; }; }; }
dump() { for i in $(seq 1 30); do [ $(grep -a -c "FBT: done" $L) -gt $F0 ] && break; sleep 2; done; sleep 2; }
ph() { alive; F0=$(grep -a -c "FBT: done" $L); mk "temp $(bigt)"; mk "$1 start"; $C "sysctl kern.hakios.sweetfb_trace_go=$2"; sleep 0.5; }
P0=$(bbpid); dev() { [ "$(bbpid)" = "$P0" ] || { mk "backboardd changed $P0 -> $(bbpid): stop"; echo PATH-CHANGED; exit 4; }; }
cool() { for i in $(seq 1 40); do t=$(bigt); awk -v t="$t" 'BEGIN{exit !(t<52.0)}' && break; sleep 10; done; mk "cool $(bigt)"; }
home
for r in $(seq 1 $R); do cool; dev
 hc f$r; ph flicks-r$r 14; for i in $(seq 1 5); do Cs "touch 850 500 150 500 120" 1.2; Cs "touch 150 500 850 500 120" 1.2; done; mk "flicks-r$r end"; dump; dev
 Cs "button menu" 2; Cs "touch 848 600" 5
 ph settings-r$r 14; for i in 1 2; do Cs "touch 500 800 500 300 100" 1.5; Cs "touch 500 800 500 300 100" 1.5; Cs "touch 500 300 500 800 100" 1.5; Cs "touch 500 300 500 800 100" 1.5; done; mk "settings-r$r end"; dump; dev
 Cs "button menu" 4
 ph openclose-r$r 16; for i in 1 2 3; do Cs "touch 848 600" 2.5; Cs "button menu" 2.5; done; mk "openclose-r$r end"; dump; dev
 Cs "button menu" 2; sleep 15; dev
done
for r in $(seq 1 $R); do cool; dev
 Cs "touch 848 600" 3; Cs "button menu" 2; hc s$r
 ph switcher-r$r 14; Cs "touch 500 997 500 550 600" 2; for i in 1 2 3 4; do Cs "touch 300 500 900 500 150" 1.2; Cs "touch 900 500 300 500 150" 1.2; done; Cs "button menu" 1.5; mk "switcher-r$r end"; dump; dev
 Cs "button menu" 2; sleep 15
done
( cd $RUN && py fa.py $M > $RUN/fa.txt ) && python3 - $RUN <<'PY'
import json, sys, os
run = sys.argv[1]; s = json.load(open(os.path.join(run, 'fa-summary-fps.json'))).get('fps', {})
json.dump({g: dict(fps=v['fps'], gt33=v['gt33'], per=v['per'], temps=v['temps']) for g, v in s.items()}, open(os.path.join(run, 'results', 'fps.json'), 'w'), indent=1)
PY
mk "FPS-DONE"
