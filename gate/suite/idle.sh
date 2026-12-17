#!/bin/bash
# gate suite/idle.sh SECONDS: locked and dark for SECONDS (idle30.sh's method, lockhang-1214/gpufault-1215), one wake
# press (extra presses counted), then the window's counts: sensor power-ups (FIRST FRAME), cameracaptured exits,
# sleep attempts ("Sleep Reason"), ReportMemoryException, crash exits, max temp -> results/idle.json.
. "$GATE/lib/common.sh"; S=$1; M=$RUN/marks-idle.txt; echo "log $L" > $M
DARK='fade-off: display off \(28\) sent|SWEET FB: display off|lock blank: black'; LIT='fade-off: display on \(29\) sent|SWEET FB: display on|lock blank: lit again'
home; a=$(( $(lnow)+1 )); t0=$(date +%s); mk "lock, idle $S s"; Cs "button lock" 5
tail -n +$a $L | grep -a -q -E "$DARK" && mk dark || mk "NOT DARK"
while [ $(( $(date +%s) - t0 )) -lt $S ]; do alive; sleep 20; done
b0=$(( $(lnow)+1 )); mk wake; Cs "button lock" 2; ex=0
while ! tail -n +$b0 $L | grep -a -q -E "$LIT" && [ $ex -lt 3 ]; do ex=$((ex+1)); mk "extra press $ex"; Cs "button lock" 2; done
Cs "button home" 3; b=$(lnow); shot idle-wake >/dev/null; mk "IDLE-END extra $ex"
py analyze.py window $L $a $b | python3 -c "import json,sys; d=json.load(sys.stdin); d['seconds']=$(( $(date +%s) - t0 )); d['extra']=$ex; json.dump(d, open('$RUN/results/idle.json','w'), indent=1)"
