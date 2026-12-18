#!/bin/bash
# gate suite/stress.sh SECONDS: mixed use for SECONDS, then the window's counts (results/stress.json):
# each cycle: Home page 1 -> Today view -> back, page 2 -> back (WidgetRenderer and the poster drawing: the AFBC fault's
# trigger, gpufault-1215); Settings opened and closed (app open/close); every 5th cycle the app switcher; every 10th
# Settings -> Wallpaper (phones/*.conf WP_STEPS), the carousel swiped both ways, Home. Never Camera, never the torch,
# nothing that makes sound or vibrates. Stops on HOT/STOP. Counts: GPU faults (as_fault), failed chains / command
# buffers, markers written, crash exits and loops, kills (allow/exits.allow), CRASH lines.
. "$GATE/lib/common.sh"; S=$1; M=$RUN/marks-stress.txt; echo "log $L" > $M
a=$(( $(lnow)+1 )); t0=$(date +%s); n=0; home; screenok stress-start
while [ $(( $(date +%s) - t0 )) -lt $S ]; do alive; n=$((n+1))
 Cs "touch 150 500 850 500 120" 2.5; Cs "touch 850 500 150 500 120" 2.5
 Cs "touch 850 500 150 500 120" 2.5; Cs "touch 150 500 850 500 120" 2.5
 Cs "touch 848 600" 3; Cs "touch 500 800 500 300 100" 1.5; Cs "touch 500 300 500 800 100" 1.5; Cs "button menu" 3
 [ $((n % 5)) = 0 ] && { Cs "touch 500 997 500 550 600" 2; Cs "touch 300 500 900 500 150" 1.5; Cs "button menu" 3; }
 if [ $((n % 10)) = 0 ]; then Cs "touch 848 600" 3; IFS='|' read -ra st <<< "$WP_STEPS"; for s in "${st[@]}"; do Cs "$s" 3; done
  [ $((n % 60)) = 10 ] && shot stress-wp-$n >/dev/null
  for i in 1 2 3; do Cs "touch 900 500 200 500 150" 2; Cs "touch 200 500 900 500 150" 2; done; Cs "$WP_BACK" 2; Cs "$WP_BACK" 2; home; fi
 [ $((n % 30)) = 0 ] && { home; mk "cycle $n temp $(bigt)"; }
done; home; b=$(lnow); mk "STRESS-END cycles $n"
py analyze.py window $L $a $b | python3 -c "import json,sys; d=json.load(sys.stdin); d['seconds']=$(( $(date +%s) - t0 )); d['cycles']=$n; json.dump(d, open('$RUN/results/stress.json','w'), indent=1)"
