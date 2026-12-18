#!/bin/bash
# gate suite/lock.sh N: N lock/wake cycles (dark W s from 3-40 s). Each cycle: Power (lock), W s, must be dark; Power (wake),
# must light on that first press (else extra presses, at most 3: a lost wake press); wake latency; Home; a shot every 10th.
# Dark/lit come from the kernel's own lines, either path: sweetfb_fadeoff ("fade-off: display off (28) sent" / "display
# on (29) sent ... N ms after the Power press") or the older pixel fade ("SWEET FB: display off" / "SWEET FB: display on").
# Also writes the tear check: tear-free only if every lock blanked through the panel (DCS 28) before any black frame,
# and the drift check (py/drift.py): before cycle 1 and after cycle N a snapshot (Home shot, lock-screen shot, phone
# clock, kern.hakios.panel_state at a fixed level); cN must equal c0 (owner 17 Dec: colours more blown out per lock).
# DRIFT_TEST=k (proof only, never in a real run): from cycle k on, each cycle sends a different colour block mode
# (kern.hakios.panel_color 2/1 alternating, ending on 2) so the panel really drifts; the check must FAIL. Mode 1 is restored after the
# snapshot.
. "$GATE/lib/common.sh"; N=$1; M=$RUN/marks-lock.txt; echo "log $L" > $M
DARK='fade-off: display off \(28\) sent|SWEET FB: display off|lock blank: black'
LIT='fade-off: display on \(29\) sent|SWEET FB: display on|lock blank: lit again'
since() { tail -n +$1 $L | grep -a -E "$2"; }
LV=$(python3 -c "import json;print(json.load(open('$GATE/thresholds.json'))['lockdrift']['level'])")
# snap TAG: Home shot; lock, one wake press, lock-screen shot, Home; clock; the panel's registers read back at level LV.
# The console interleaves other lines into the dev shell's (a cpufreq_gov line glued to "sh| Thu 14:03 PST" on 17 Dec):
# take only the matching part.
snap() { home; sleep 3; shot drift-home-$1 >/dev/null; Cs "button lock" 5; Cs "button lock" 3; shot drift-lock-$1 >/dev/null
 Cs "button home" 3; home; x "date '+%a %H:%M %Z'" | grep -a -oE '[A-Z][a-z]{2} [0-9]{1,2}:[0-9]{2} [A-Z]{2,5}' | tail -1 > $RUN/results/clock-$1.txt
 x "sysctl kern.hakios.brightness=$LV" >/dev/null; sleep 1
 x "sysctl -n kern.hakios.panel_state" | grep -a -oE 'level -?[0-9]+ 0A .*(NOT-AS-SENT|AS-SENT)' | tail -1 > $RUN/results/panelstate-$1.txt
 mk "snap $1 panel $(cat $RUN/results/panelstate-$1.txt)"; }
WS=(3 8 15 5 25 4 12 6 40 10); c0=$(( $(lnow)+1 )); bb0=$(bbpid); mk "START bbd $bb0"; snap c0
panel=0; pixel=0
for k in $(seq 1 $N); do alive
 t=$(bigt); awk -v t="$t" 'BEGIN{exit !(t>=78.0)}' && { mk "warm $t: 60 s"; sleep 60; }
 W=${WS[$(( (k-1) % 10 ))]}; a=$(( $(lnow)+1 ))
 [ -n "${DRIFT_TEST:-}" ] && [ $k -ge $DRIFT_TEST ] && { m=$(( 2 - (N - k) % 2 )); x "sysctl kern.hakios.panel_color=$m" >/dev/null; mk "c$k DRIFT_TEST panel_color=$m"; }
 mk "c$k lock W=$W"; Cs "button lock" $W
 dk=$(since $a "$DARK" | wc -l | tr -d ' '); [ "$dk" -gt 0 ] && dk=1
 since $a 'fade-off: display off \(28\) sent' | grep -q . && panel=$((panel+1)) || { since $a 'SWEET FB: display off' | grep -q . && pixel=$((pixel+1)); }
 b=$(( $(lnow)+1 )); tw=$(date -u +%s); mk "c$k wake"; Cs "button lock" 2; ex=0
 while ! since $b "$LIT" | grep -q . && [ $ex -lt 3 ]; do ex=$((ex+1)); mk "c$k extra press $ex"; Cs "button lock" 2; done
 # fade-off kernels log the framebuffer's "SWEET FB: display on" first and the panel's "display on (29) sent ... (N ms after the
 # Power press)" when it is really lit: take the latter's ms when it is there
 onl=$(since $b 'fade-off: display on \(29\) sent' | head -1); [ -n "$onl" ] || onl=$(since $b "$LIT" | head -1)
 ms=$(echo "$onl" | grep -oE "\(-?[0-9]+ ms after the Power press" | grep -oE "\-?[0-9]+")
 if [ -n "$ms" ]; then ws=$(awk -v m=$ms 'BEGIN{printf "%.3f", m/1000}')
 elif [ -n "$onl" ]; then
  # older kernels: whole-second log stamps only. Count from the console's own "usb> button lock" line (the press as the
  # phone got it; the console can lag the mini's send by 1-3 s), so wake_s has 1 s resolution here (<=1 passes)
  pl=$(since $b 'usb> button lock' | head -1); [ -n "$pl" ] && tw=$(date -u -j -f "%Y-%m-%d %H:%M:%S" "$(date -u +%F) ${pl:0:8}" +%s 2>/dev/null)
  h=${onl:0:8}; ts=$(date -u -j -f "%Y-%m-%d %H:%M:%S" "$(date -u +%F) $h" +%s 2>/dev/null); ws=$(( ts - tw )); [ $ws -lt 0 ] && ws=0
 else ws=-; fi
 Cs "button home" 3; [ $((k % 10)) = 0 ] && shot lock-c$k >/dev/null
 mk "c$k RESULT W=$W dark=$dk extra=$ex wake_s=$ws temp=$(bigt)"
 case " ${SNAP_AT:-} " in *" $k "*) snap c$k;; esac   # SNAP_AT="10 25": extra snapshots (proof runs; drift.py RUN c0 c10)
done
snap cN; py drift.py $RUN c0 cN > $RUN/results/lockdrift.json
[ -n "${DRIFT_TEST:-}" ] && { x "sysctl kern.hakios.panel_color=1" >/dev/null; mk "DRIFT_TEST: panel_color=1 (d65) restored"; }
cr=$(tail -n +$c0 $L | grep -a -c -E "CRASH [^ ]+\[[0-9]+\] sig"); mk "END bbd $(bbpid) (start $bb0) crash-lines $cr"
py analyze.py lock $M > $RUN/results/lock.json
if [ $panel = $N ]; then ok=true; d="every lock ($panel/$N) turned the panel off (DCS 28) before the black frame: no pixel fade, nothing to tear"
else ok=false; d="$pixel/$N locks went dark by the CPU pixel fade (SWEET FB: display off without fade-off's DCS 28): the off fade tears in bands; $panel/$N through the panel"; fi
printf '{"ok": %s, "detail": "%s", "panel": %d, "pixel": %d, "cycles": %d}\n' $ok "$d" $panel $pixel $N > $RUN/results/tear.json
mk "LOCK-DONE"
