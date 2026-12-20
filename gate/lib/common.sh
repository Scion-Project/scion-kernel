# gate lib/common.sh (sourced): the phone's console, marks, heat, shots and the dev shell, for one named phone.
# Needs GATE (the gate/ directory), PHONE (p1|p2) and RUN (the run directory). From the agents' scripts
# (phone2-migrate-1211/common.sh, gpufault-1215/env.sh x.sh s.sh, fadeoff-1216/lc.sh), with the phone as a parameter.
. "$GATE/phones/$PHONE.conf"
. "$GATE/lib/quiet-hours.sh"   # quiet_hours WHAT: no reboot or flash between 21:00 and 08:00 Europe/Dublin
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
# --- the motor stays still (quiet_motor) ----------------------------------------------------------------------------
# Test phones are silent, the vibration motor included (scripted taps, the keyboard and boots made it buzz in the house,
# 18 Dec). quiet_motor WHY: kern.hakios.haptics=0 when the kernel has it (xnu starlte_haptic.c: the motor stilled at once,
# iOS's writes dropped); else, when /dev/hakios-haptic exists and is not mode 000, chmod 000 it and kill audiomxd (launchd
# starts it again as mobile, which can no longer open the motor; until the next boot). One mark line says what it did.
# Run at every attach (this file sourced, once per boot of the phone: $PB/.quiet-motor holds the console log and how
# many SpringBoard starts it has shown) and after every boot lib/install.sh (so channel/revert.sh) and gate.sh wait for.
# GATE_HAPTICS=1 leaves the motor as the image booted it: only for a haptics leg with the owner present.
# tests/quiet_motor_test.sh checks the commands each case sends.
BOOTEV='SWEET LIMITS: SpringBoard|SBMTLC\[[0-9]+ SpringBoard\]'; QM_DEV=/dev/hakios-haptic
qm_say() { mk "QUIET-MOTOR $1: $2"; echo "QUIET-MOTOR $1: $2" >&2; }
quiet_motor() { local why=${1:-now} o
 [ "${GATE_HAPTICS:-0}" = 1 ] && { qm_say $why "GATE_HAPTICS=1: the motor left as the image booted it (owner present)"; return 0; }
 echo "$L $(grep -a -c -E "$BOOTEV" $L 2>/dev/null)" > $PB/.quiet-motor   # this boot done (a no-answer too: one 75 s wait a boot)
 o=$(x "sysctl -w kern.hakios.haptics=0 >/dev/null 2>&1 && echo QM=sysctl")
 case "$o" in *QM=sysctl*) qm_say $why "kern.hakios.haptics=0 (the motor stilled, iOS's writes dropped)"; return 0;; *rc=*) ;;
  *) qm_say $why "NO ANSWER from the dev shell: the motor is NOT known to be still"; return 1;; esac
 o=$(x "[ -e $QM_DEV ] && ls -l $QM_DEV || echo QM=none")
 case "$o" in *QM=none*) qm_say $why "no kern.hakios.haptics, no $QM_DEV (this boot made no motor): nothing to do"; return 0;;
  *c---------*) qm_say $why "no kern.hakios.haptics; $QM_DEV already mode 000: nothing to do"; return 0;; esac
 o=$(x "chmod 000 $QM_DEV && killall audiomxd; ls -l $QM_DEV")
 case "$o" in *c---------*) qm_say $why "no kern.hakios.haptics: chmod 000 $QM_DEV, killall audiomxd (until the next boot)";;
  *) qm_say $why "no kern.hakios.haptics: chmod 000 $QM_DEV FAILED ($(echo $o | cut -c1-80))"; return 1;; esac; }
quiet_attach() { local n; n=$(grep -a -c -E "$BOOTEV" $L 2>/dev/null) || return 0; [ "${n:-0}" -gt 0 ] || return 0
 [ "$(cat $PB/.quiet-motor 2>/dev/null)" = "$L $n" ] || quiet_motor attach; }
# --- the display at the end of a slot ---------------------------------------------------------------------------------
# Owner, 20 Dec: a phone was left lit at brightness 97 on a static Home screen for 5.5 h (AMOLED burn-in). Every slot ends
# with the display dark: screen_dark WHY reads the kernel's last display line (DISP_DARK / DISP_LIT, as suite/lock.sh);
# dark: nothing sent. Lit or not known: one Power press, then up to 8 s for a dark line; a press that lit it instead is
# pressed again (at most 3). Marks SCREEN-DARK or SCREEN-LIT (rc 1). No other button, no gesture. gate.sh runs it on exit,
# tools/slot-end.sh for any other slot. tests/screen_dark_test.sh.
DISP_DARK='fade-off: display off \(28\) sent|SWEET FB: display off|lock blank: black'
DISP_LIT='fade-off: display on \(29\) sent|SWEET FB: display on|lock blank: lit again'
disp_state() { local e; e=$(grep -a -E "$DISP_DARK|$DISP_LIT" $L 2>/dev/null | tail -1)
 if [ -z "$e" ]; then echo unknown; elif echo "$e" | grep -q -E "$DISP_DARK"; then echo dark; else echo lit; fi; }
screen_dark() { local why=${1:-end} st n a t; st=$(disp_state)
 [ "$st" = dark ] && { mk "SCREEN-DARK $why: already dark"; echo "SCREEN-DARK $why: already dark"; return 0; }
 for n in 1 2 3; do a=$(( $(lnow)+1 )); $C "button lock"; echo "$(date +%s) lock $(wc -c < $L)" > $SCR
  for t in $(seq 1 16); do sleep 0.5; tail -n +$a $L | grep -a -q -E "$DISP_DARK|$DISP_LIT" && break; done
  [ "$(disp_state)" = dark ] && { mk "SCREEN-DARK $why: dark after $n press(es) (was $st)"; echo "SCREEN-DARK $why: $n press(es)"; return 0; }; done
 mk "SCREEN-LIT $why: 3 presses, no dark line"; echo "SCREEN-LIT $why: 3 presses, no dark line"; return 1; }
# install.sh sources this with GATE_QUIET_AT_SOURCE=0 (the phone may be in TWRP then) and calls quiet_motor after its boot
[ "${GATE_QUIET_AT_SOURCE:-1}" = 0 ] || quiet_attach
