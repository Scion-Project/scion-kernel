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
# (and $RUN/LOCKSCREEN, written by the gesture guard below: the lock screen was seen where a gesture was due)
alive() { [ -e $RUN/HOT ] && { mk "HOT-STOP"; echo HOT-STOP; exit 3; }; [ -e $RUN/STOP ] && { mk "STOP"; echo STOP; exit 4; }
 [ -e $RUN/LOCKSCREEN ] && { mk "LOCK-SCREEN-STOP"; echo LOCK-SCREEN-STOP; exit 7; }; return 0; }
# Cs CMD SECS: one console command, then SECS s. Every "touch" (tap or swipe) goes through the gesture guard first.
Cs() { alive; case "$1" in touch*) unlocked || screenok guard-$(date +%H%M%S) || { mk "UNLOCK-UNPROVEN: '$1' not sent"; echo UNLOCK-UNPROVEN; exit 8; };;
  "button lock"*) echo "$(date +%s) lock $(wc -c < $L)" > $SCR;; esac
 $C "$1"; date +%s > $SCR-act; sleep $2; }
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
# --- the gesture guard ----------------------------------------------------------------------------------------------
# 18 Dec: backboardd restarted by hand left a phone on the lock screen, and a scripted Home-page swipe (touch 850 500 150
# 500 120) opened the Camera from it. So no "touch" reaches the phone unless SpringBoard is known to be unlocked: a shot
# classified as Home (screenok; py/img.py screen: edge layout against this run's Home shot and the phone's Home refs),
# after which the console shows nothing that can lock or restart it (LOCKEV: a lock press from anyone, the display going
# off (auto-lock included), backboardd or SpringBoard starting), and no gap over SCREEN_IDLE_S s between commands. An
# app opened from that Home keeps it. Otherwise Cs takes the shot itself: the lock screen is a hard stop (LOCK-SCREEN-STOP,
# exit 7; $RUN/LOCKSCREEN stops every later step of every suite), any other screen stops the suite (UNLOCK-UNPROVEN,
# exit 8). The guard never unlocks and never presses anything. Stamp $RUN/.screen = "EPOCH home|lock|other LOGBYTES".
LOCKEV='usb> button lock|fade-off: display off|SWEET FB: display off|lock blank: black|exec (SpringBoard|backboardd)[[:space:]]*$|MTL2\[[0-9]+ (SpringBoard|backboardd)\]: device'
SCREEN_IDLE_S=${SCREEN_IDLE_S:-120}; SCR=$RUN/.screen; REFS=${REFDIR:-$GATE/baseline/refs/$PHONE}
unlocked() { local t st off la; read -r t st off 2>/dev/null < $SCR && [ "$st" = home ] || return 1
 la=$(cat $SCR-act 2>/dev/null || echo $t); [ "$la" -lt "$t" ] && la=$t; [ $(( $(date +%s) - la )) -le $SCREEN_IDLE_S ] || return 1
 [ "$(wc -c < $L)" -ge "$off" ] && ! tail -c +$((off + 1)) $L | grep -a -q -E "$LOCKEV"; }
# screenok NAME: a shot, classified. Home -> stamp, 0. Lock screen -> LOCK-SCREEN-STOP (exit 7). Anything else -> 1.
screenok() { local off=$(wc -c < $L) st; touch $RUN/.still; shot $1 >/dev/null; rm -f $RUN/.still
 [ -s $RUN/shots/$1.png ] || { mk "screen $1: no shot"; echo "$(date +%s) other $off" > $SCR; return 1; }
 st=$(py img.py screen $RUN/shots/$1.png --home $RUN/shots/home.png $REFS/home.png $REFS/*/home.png --lock $REFS/lock.png $REFS/*/lock.png $RUN/shots/lock.png)
 mk "screen $1 $st"; echo "$(date +%s) ${st%% *} $off" > $SCR
 case "$st" in home\ *) return 0;; lock\ *) echo "$(date -u +%T) $1 $st" >> $RUN/LOCKSCREEN; mk "LOCK-SCREEN-STOP $1"; echo LOCK-SCREEN-STOP; exit 7;; esac; return 1; }
# Lock-screen work opts in per gesture, by name (lockgest NAME SECS; nothing else is sent on the lock screen): suite/walk.sh's
# lock steps and suite/cc.sh's lock cycles. Each is a vertical move (|dx| <= 20) or a hold on the poster, every point above
# y 850: never the right-to-left swipe that opens the Camera, never the bottom corners (Camera, torch) or the bottom edge
# (lgsafe checks it again before sending; tests/gesture_guard_test.sh checks the table). No tap inside Control Centre
# while locked: its tiles (torch, camera, screen recording, mic) are not mapped from reference shots, so Control Centre
# opened on the lock screen is closed with the Home button.
#   cc-pull-topright   Control Centre pulled down from the top-right edge (x 910, from y 10)
#   nc-up-centre       Notification Centre, swipe up in mid-screen (y 700 -> 300)
#   nc-down-centre     and back down (y 300 -> 700)
#   customise-hold     a 1.5 s hold on the poster under the clock (500 400): the customise view, left with Home
LOCK_GESTURES='cc-pull-topright=touch 910 10 910 450 300|nc-up-centre=touch 500 700 500 300 200|nc-down-centre=touch 500 300 500 700 200|customise-hold=touch 500 400 500 400 1500'
lgsafe() { local a; read -ra a <<< "$1"; [ "${a[0]}" = touch ] && [ ${#a[@]} = 6 ] || return 1   # no plain taps
 local x1=${a[1]} y1=${a[2]} x2=${a[3]} y2=${a[4]} dx; dx=$((x2 - x1)); dx=${dx#-}; [ $dx -le 20 ] && [ $y1 -lt 850 ] && [ $y2 -lt 850 ]; }
lockgest() { local g c; IFS='|' read -ra g <<< "$LOCK_GESTURES"
 for c in "${g[@]}"; do [ "${c%%=*}" = "$1" ] || continue; alive; lgsafe "${c#*=}" || break; mk "lockgest $1"; $C "${c#*=}"; date +%s > $SCR-act; sleep $2; return 0; done
 mk "LOCKGEST-REFUSED $1"; echo "LOCKGEST-REFUSED $1"; exit 9; }
