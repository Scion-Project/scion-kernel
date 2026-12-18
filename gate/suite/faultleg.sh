#!/bin/bash
# gate suite/faultleg.sh SECONDS: the GPU-fault leg = the workload that produced the original AFBC faults (notes/scion/
# gpufault-1215.md, flickS.sh: thousands of as_fault lines an hour before sk #756): from Home page 1, the Today view and back,
# then page 2 and back, one round every ~10 s (WidgetRenderer redraws its widgets: new AFBC textures on recycled buffers);
# Home every 30 rounds. Counts as stress does -> results/faultleg.json. Never Camera, nothing that sounds or vibrates.
. "$GATE/lib/common.sh"; S=$1; M=$RUN/marks-faultleg.txt; echo "log $L" > $M
a=$(( $(lnow)+1 )); t0=$(date +%s); n=0; home; screenok faultleg-start
while [ $(( $(date +%s) - t0 )) -lt $S ]; do alive; n=$((n+1))
 Cs "touch 150 500 850 500 120" 2.5; Cs "touch 850 500 150 500 120" 2.5
 Cs "touch 850 500 150 500 120" 2.5; Cs "touch 150 500 850 500 120" 2.5
 [ $((n % 30)) = 0 ] && { home; mk "round $n temp $(bigt) faults $(tail -n +$a $L | grep -a -c 'as_fault=0x')"; }
done; home; b=$(lnow); mk "FAULTLEG-END rounds $n"
py analyze.py window $L $a $b | python3 -c "import json,sys; d=json.load(sys.stdin); d['seconds']=$(( $(date +%s) - t0 )); d['cycles']=$n; json.dump(d, open('$RUN/results/faultleg.json','w'), indent=1)"
