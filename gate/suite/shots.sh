#!/bin/bash
# gate suite/shots.sh: three pictures in a fixed state, each compared with the phone's reference (baseline/refs/PHONE/)
# by img.py (per-region colour mean, saturation, highlight clipping, black share; SSIM): Home page 1; the lock screen
# (clock and poster, after a lock and one wake press, before any swipe); Settings at the top of its root list.
# References are per wallpaper phase (refs/PHONE/<phase>/, see py/shotjudge.py: the stock wallpaper follows the clock).
# With MAKE_REFS=1 [REF_PHASE=night] the pictures become that phase's references (bootstrap; list them in refs/README.md).
. "$GATE/lib/common.sh"; REF=${REFDIR:-$GATE/baseline/refs/$PHONE}; mkdir -p $REF
home; sleep 5; shot home
Cs "button lock" 5; Cs "button lock" 3; shot lock; Cs "button home" 3; home; screenok shots-unlocked   # Home again before any tap
# Settings restores its last screen, sheets included: a card sheet left open (e.g. Apple Account sign-in, seen on p2
# 18 Dec, settings ssim 0.217) is closed by its X (top left, below the back button); on the plain list that point is the
# large "Settings" title, so the tap is harmless when no sheet is open.
Cs "touch 848 600" 4; Cs "${SHEET_CLOSE:-touch 100 103}" 2; Cs "$WP_BACK" 2; Cs "$WP_BACK" 2; Cs "touch 500 300 500 900 100" 1.5; Cs "touch 500 300 500 900 100" 2; shot settings; home
x "date '+%a %H:%M %Z'" | head -1 > $RUN/results/phone-clock.txt   # the wallpaper follows the phone's clock
MK=; [ "${MAKE_REFS:-0}" = 1 ] && MK="--make ${REF_PHASE:-day}"
python3 $GATE/py/shotjudge.py $RUN $REF $MK
