# gate lib/common.sh (sourced): the phone's console, marks, heat, shots and the dev shell, for one named phone.
# Needs GATE (the gate/ directory), PHONE (p1|p2) and RUN (the run directory). From the agents' scripts
# (phone2-migrate-1211/common.sh, gpufault-1215/env.sh x.sh s.sh, fadeoff-1216/lc.sh), with the phone as a parameter.
. "$GATE/phones/$PHONE.conf"
C=$PB/con.sh; SHOT=$PB/shot.sh; export ANDROID_SERIAL=$SERIAL
L=$(cat $PB/logs/current); M=${M:-$RUN/marks.txt}; mkdir -p $RUN/results $RUN/shots
mk() { echo "$(date -u +%T) $1" >> $M; }
lnow() { wc -l < $L | tr -d ' '; }
bigt() { tail -c 30000 $L | grep -a -oE "temp big [0-9]+\.[0-9] lit" | tail -1 | awk '{print $3}'; }
# the heat watcher (suite/heat.sh) writes $RUN/HOT; every suite stops at its next step
alive() { [ -e $RUN/HOT ] && { mk "HOT-STOP"; echo HOT-STOP; exit 3; }; [ -e $RUN/STOP ] && { mk "STOP"; echo STOP; exit 4; }; return 0; }
Cs() { alive; $C "$1"; sleep $2; }
# shot NAME: one usb shot into $RUN/shots/NAME.png (+ .jpg), at least 30 s after the previous one on this phone (rule:
# at most one usb shot per 30 s; a stamp shared by every gate run on the phone); one retry, else exit 6.
shot() { alive; local st=$PB/.gate-lastshot; [ -f $st ] && { d=$(( $(date +%s) - $(cat $st) )); [ $d -lt 30 ] && sleep $((30 - d)); }
 rm -f $RUN/shots/$1.png; ( cd $PB && ./shot.sh "$(python3 -c 'import os,sys;print(os.path.relpath(sys.argv[1],sys.argv[2]))' $RUN/shots/$1.png $PB)" ) 2>&1 | tail -1; date +%s > $st
 [ -s $RUN/shots/$1.png ] || { mk "SHOT FAILED $1: one retry in 30 s"; sleep 30; ( cd $PB && ./shot.sh "$(python3 -c 'import os,sys;print(os.path.relpath(sys.argv[1],sys.argv[2]))' $RUN/shots/$1.png $PB)" ) 2>&1 | tail -1; date +%s > $st; }
 [ -s $RUN/shots/$1.png ] || { mk "SHOT FAILED twice $1"; return 6; }
 mk "shot $1 big $(bigt)"; sips -s format jpeg -Z 1000 $RUN/shots/$1.png --out $RUN/shots/$1.jpg >/dev/null 2>&1; }
# x 'cmd': the phone's dev shell (one line under ~120 chars), its output lines
x() { local a=$(( $(lnow)+1 )) n0=$(grep -a -c "sh| rc=" $L); [ ${#1} -gt 118 ] && { echo "TOO LONG"; return 2; }
 $C "sh $1"; for i in $(seq 1 150); do sleep 0.5; [ "$(grep -a -c 'sh| rc=' $L)" -gt "$n0" ] && break; done
 tail -n +$a $L | grep -a "sh| " | cut -c10- | sed 's/^sh| //'; }
bbpid() { grep -a -E 'backboardd\]: device' $L | tail -1 | grep -oE 'MTL2\[[0-9]+' | tr -d 'MTL2['; }
# home: Home pressed twice (back on page 1 from anywhere)
home() { Cs "button menu" 3; Cs "button menu" 3; }
py() { python3 "$GATE/py/$@"; }
