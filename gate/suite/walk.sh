#!/bin/bash
# gate suite/walk.sh [PASSES]: the UI walk. It visits every Liquid Glass surface the render server (backboardd) draws:
# Control Centre from Home (each module's expanded view: connectivity, media, brightness, volume, focus, timer, screen
# mirroring; its pages; edit mode; the brightness slider dragged and put back), Notification Centre, Spotlight (both ways
# in, keyboard up), Today view, the app switcher, jiggle mode, an icon's context menu, Settings and six top-level pages
# and its search field (keyboard), Safari, Notes, the volume HUD, the lock screen (Control Centre, notifications,
# customise), in dark and in light appearance (toggled from the brightness module, put back). Never Camera, the QR
# scanner, the torch or the power button; nothing that toggles radios or makes sound.
# The same walk makes the journal the warm shader cache is built from (docs/ios27/NATIVE-METAL.md, "The native shader
# cache") and is the gate's cc leg (suite/cc.sh), so what the gate checks is exactly what the cache covers.
# Coordinates are con.sh's 0-1000 (phone 2, iOS 27 24B156 layout); each step is marked in $M ("walk STEP").
. "$GATE/lib/common.sh"; P=${1:-1}; M=${M:-$RUN/marks-walk.txt}
# No step may start a capture (18 Dec: the context menu's "New Audio Recording" in Notes was once chosen). After each
# step the console since its mark is read for a capture process starting: a microphone or camera client (Voice Memos,
# Camera), Notes launched by any step but "notes", or speech recognition (what Notes' recording starts) outside "notes"
# and the step after it (opening Notes starts it too: T33, 18 Dec, 12:27:29 Notes, 12:27:31 localspeechrecognition).
# Each hit goes to results/walk-recording.txt, which fails the cc leg (py/report.py); the processes are killed at once.
REC='exec (localspeechrecognition|VoiceMemos|Camera|CameraUI|MobileNotes)$'; PREV=
# A step "lock:NAME@S" is a lock-screen gesture (lib/common.sh lockgest: by name, from LOCK_GESTURES only); every other
# "touch" goes through Cs's gesture guard (only on an unlocked SpringBoard).
w() { local n=$1 a=$(( $(lnow)+1 )) h ok c; mk "walk $n"; shift
 for s in "$@"; do c=${s%@*}; case "$c" in lock:*) lockgest "${c#lock:}" "${s##*@}";; *) Cs "$c" "${s##*@}";; esac; done
 case "$n" in notes) ok='MobileNotes|localspeechrecognition';; *) [ "$PREV" = notes ] && ok=localspeechrecognition || ok='^$';; esac
 h=$(tail -n +$a $L | cut -c10- | grep -a -E "$REC" | grep -v -E "$ok" | sort -u | tr '\n' ' '); PREV=$n
 [ -z "$h" ] || { echo "$n: $h" >> $RUN/results/walk-recording.txt; mk "WALK-RECORDING $n: $h"
  x "killall -9 VoiceMemos Camera localspeechrecognition" > /dev/null; }; }
CCO="touch 910 10 910 450 300@3"; MENU="button menu@2.5"
for p in $(seq 1 $P); do home; screenok walk-start-$p
 for appearance in first second; do
  w "cc open" "$CCO" "$MENU"
  for m in "connectivity:294 250" "media:706 250" "brightness:603 457" "volume:809 457" "focus:285 504" "timer:182 607"; do
   w "cc ${m%%:*}" "$CCO" "touch ${m#*:} ${m#*:} 900@3" "$MENU"; done
  w "cc mirroring" "$CCO" "touch 809 607@3" "$MENU"
  w "cc slider" "$CCO" "touch 603 540 603 400 500@1.5" "touch 603 400 603 540 500@1.5" "$MENU"
  w "cc pages" "$CCO" "touch 500 850 500 250 250@2" "touch 500 850 500 250 250@2" "touch 500 250 500 850 250@2" "touch 500 250 500 850 250@2" "$MENU"
  w "cc edit" "$CCO" "touch 126 43@3" "$MENU" "$MENU"
  w "nc" "touch 250 5 250 650 300@3" "touch 500 800 500 400 200@2" "$MENU"
  w "spotlight pill" "touch 500 831@3" "$MENU"
  w "spotlight pull" "touch 500 400 500 700 200@3" "$MENU"
  w "today" "touch 150 500 850 500 120@3" "touch 850 500 150 500 120@2"
  w "switcher" "touch 500 997 500 550 600@3" "touch 300 500 900 500 150@2" "$MENU"
  w "jiggle" "touch 500 760 500 760 1500@3" "$MENU" "$MENU"
  # the menu is shown and dismissed, never chosen from: its item under 500 760 was Notes' "New Audio Recording" (18 Dec)
  w "context menu" "touch 382 486 382 486 900@3" "$MENU"
  w "settings" "touch 853 593@3"
  for r in "wifi:521" "bluetooth:581" "battery:643" "general:744" "accessibility:806" "appearance:867"; do
   w "settings ${r%%:*}" "touch 294 ${r#*:}@3" "touch 70 65@2"; done
  w "settings search" "touch 500 939@3" "$MENU" "$MENU"
  w "safari" "touch 382 950@4" "touch 500 700 500 300 150@2" "$MENU"
  w "notes" "touch 382 486@3" "$MENU"
  w "volume hud" "button volup@1.5" "button voldown@2"
  # on the lock screen only named gestures (lib/common.sh LOCK_GESTURES), no tap inside Control Centre: closed with Home
  w "lock cc" "button lock@2" "button lock@2" "lock:cc-pull-topright@3" "$MENU"
  w "lock nc" "lock:nc-up-centre@2" "lock:nc-down-centre@2"
  w "lock customise" "lock:customise-hold@3" "button home@3" "button home@3"
  home; screenok walk-unlocked-$p-$appearance; w "appearance toggle ($appearance pass done)" "$CCO" "touch 603 457 603 457 900@3" "touch 221 836@3" "$MENU" "$MENU"
 done
done; home
# and at the end: nothing left running that records (a capture started some way the console did not show)
rec=$(x "ps -A -o comm | grep -c -E 'VoiceMemos|Camera'" | grep -m1 -E '^[0-9]+$')
[ "${rec:-0}" != 0 ] && echo "end: $rec capture process(es) running" >> $RUN/results/walk-recording.txt && mk "WALK-RECORDING end: $rec"
mk "WALK-END passes $P"
