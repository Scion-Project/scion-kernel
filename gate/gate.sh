#!/bin/bash
# Scion regression gate. Runs on the Mac mini against one named phone and one candidate image; writes a PASS/FAIL report
# with numbers against the stable baseline (baseline/baseline.json).
#
#   gate.sh --phone p1|p2 --channel DIR [--quick] [--installed] [--tag TAG] [--make-refs]
#
#   --channel DIR  a channel directory (~/s9/channels/candidate, or any dir with MANIFEST, boot.img, [root.img]):
#                  installed first (lib/install.sh: BOOT + USERDATA only, read back, protected partitions compared)
#   --installed    the phone already runs DIR's image (checked against MANIFEST's boot sha256 by reading BOOT in TWRP is
#                  NOT done: the caller says so; the report records it); the run starts with a reboot from the dev shell
#   --quick        ~30 min: 10 lock cycles, 1 fps round, 10 min fault leg, 8 min stress, 5 min idle. Never promotes (PASS-QUICK).
#   --make-refs    the shots become the phone's references (bootstrap of the baseline only)
#
# Full (~3.6 h): install ~25 min, boot ~5, cc ~12 (suite/walk.sh + Control Centre cycles, while the shader caches are
# as the root shipped them: run it on a freshly installed root; with --installed the caches already grew), shots ~3, 50 lock cycles ~20, 4 fps rounds x3 ~30, fault leg 20 min, stress 2 h, idle 30 min.
# The phone's lock file must be held by the gate (GATE_HOLDER, default scion-gate). Output: ~/s9/channels/runs/TAG/
# (report.txt, report.json, results/, shots/, marks). Exit 0 PASS, 1 FAIL, 2 usage, 3 heat stop, 10 quiet hours (21:00-08:00
# Europe/Dublin, lib/quiet-hours.sh; GATE_OWNER_DRIVING=1 the owner), 7 lock-screen stop (the
# gesture guard, lib/common.sh: a tap or swipe was due and a shot showed the lock screen; RUN/LOCKSCREEN says where).
set -u; GATE=$(cd "$(dirname "$0")" && pwd); export GATE
PHONE=; CH=; QUICK=0; INST=0; TAG=; MR=0
while [ $# -gt 0 ]; do case "$1" in --phone) PHONE=$2; shift;; --channel) CH=$(cd "$2" && pwd); shift;; --quick) QUICK=1;; --installed) INST=1;;
 --tag) TAG=$2; shift;; --make-refs) MR=1;; *) sed -n 2,20p "$0"; exit 2;; esac; shift; done
[ -n "$PHONE" ] && [ -n "$CH" ] && [ -f "$GATE/phones/$PHONE.conf" ] && [ -f "$CH/MANIFEST" ] || { sed -n 2,20p "$0"; exit 2; }
. "$GATE/lib/quiet-hours.sh"; quiet_hours gate.sh || exit 10   # every run starts with an install or a reboot: not at night
TAG=${TAG:-$(grep -m1 '^name=' $CH/MANIFEST | cut -d= -f2)-$PHONE-$(date -u +%m%d%H%M)}; RUN=$HOME/s9/channels/runs/$TAG; export PHONE RUN
mkdir -p $RUN/results; . "$GATE/lib/common.sh"
head -1 $LOCK | grep -q "^HELD by .*${GATE_HOLDER:-scion-gate}" || { echo "NO-LOCK: take $LOCK first (HELD by scion-gate ...)"; exit 1; }
th() { python3 -c "import json;print(json.load(open('$GATE/thresholds.json'))$1)"; }
if [ $QUICK = 1 ]; then NL=$(th "['lock']['quick_cycles']"); NR=$(th "['fps']['quick_rounds']"); SS=$(th "['stress']['quick_seconds']"); SF=$(th "['faultleg']['quick_seconds']"); SI=$(th "['idle']['quick_seconds']"); NH=$(th "['cc']['quick_home_cycles']"); NK=$(th "['cc']['quick_lock_cycles']"); Q=--quick
else NL=$(th "['lock']['cycles']"); NR=$(th "['fps']['rounds']"); SS=$(th "['stress']['seconds']"); SF=$(th "['faultleg']['seconds']"); SI=$(th "['idle']['seconds']"); NH=$(th "['cc']['home_cycles']"); NK=$(th "['cc']['lock_cycles']"); Q=; fi
python3 - "$CH" "$RUN" "$PHONE" "$QUICK" "$INST" "$(cd $GATE && git rev-parse --short HEAD 2>/dev/null)" <<'PY'
import json, sys, time
ch, run, phone, quick, inst, gv = sys.argv[1:]
m = dict(l.strip().split('=', 1) for l in open(ch + '/MANIFEST') if '=' in l and not l.startswith('#'))
json.dump(dict(channel=ch, image=m.get('name'), boot_sha256=m.get('boot_sha256'), root_sha256=m.get('root_chunks_sha256'), sk_tree=m.get('sk_tree'),
               sk_commit=m.get('sk_commit'), phone=phone, quick=quick == '1', installed_by_gate=inst == '0', gate=gv,
               start=time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())), open(run + '/meta.json', 'w'), indent=1)
PY
step() { mk "== $1"; echo "$(date -u +%T) $1"; }
if [ $INST = 0 ]; then step install; bash $GATE/lib/install.sh $CH > $RUN/install.out 2>&1; tail -3 $RUN/install.out
 grep -q INSTALL-OK $RUN/install.out || { echo INSTALL-FAILED; python3 $GATE/py/report.py $RUN $Q; exit 1; }
else step "reboot (image already installed)"; NL0=$PB/logs/con-gate-$TAG.log; : > $NL0; echo $NL0 > $PB/logs/current; $C "sh reboot"
 for i in $(seq 1 120); do sleep 3; grep -a -q -E "SWEET LIMITS: SpringBoard|SBMTLC\[[0-9]+ SpringBoard\]" $NL0 && break; done; L=$NL0; quiet_motor boot; sleep 75; home; sleep 20; home; fi
L=$(cat $PB/logs/current); echo "log $L" > $M
trap 'L=$(cat $PB/logs/current); screen_dark gate-end >/dev/null' EXIT   # the slot ends dark, whatever stopped it (lib/common.sh)
bash $GATE/suite/heat.sh > $RUN/heat.out 2>&1 & HP=$!
bash $GATE/suite/conwatch.sh > $RUN/conwatch.out 2>&1 & CP=$!   # console stall (re-enumerate, go on) vs hang
step boot; bash $GATE/suite/boot.sh 1 > $RUN/boot.out 2>&1
step panel; bash $GATE/suite/panel.sh 1 > $RUN/panel.out 2>&1; tail -1 $RUN/panel.out
step "cc $NH+$NK"; bash $GATE/suite/cc.sh $NH $NK > $RUN/cc.out 2>&1; tail -1 $RUN/cc.out
step shots; MAKE_REFS=$MR bash $GATE/suite/shots.sh > $RUN/shots.out 2>&1; cat $RUN/shots.out
step "lock $NL"; bash $GATE/suite/lock.sh $NL > $RUN/lock.out 2>&1
step "fps $NR"; bash $GATE/suite/fps.sh $NR > $RUN/fps.out 2>&1; tail -6 $RUN/fa.txt 2>/dev/null
step "faultleg $SF"; bash $GATE/suite/faultleg.sh $SF > $RUN/faultleg.out 2>&1
step "stress $SS"; bash $GATE/suite/stress.sh $SS > $RUN/stress.out 2>&1
step "idle $SI"; bash $GATE/suite/idle.sh $SI > $RUN/idle.out 2>&1
step crash; python3 $GATE/py/analyze.py crashsigs $L 1 0 > $RUN/results/crash.json; python3 $GATE/py/analyze.py crashtimes $L 1 0 > $RUN/results/crash-times.json
touch $RUN/DONE; wait $HP $CP 2>/dev/null; L=$(cat $PB/logs/current)
python3 $GATE/py/analyze.py window $L 1 0 > $RUN/results/whole.json
step report; python3 $GATE/py/report.py $RUN $Q; rc=$?
[ -e $RUN/LOCKSCREEN ] && { echo "LOCK-SCREEN-STOP: $(head -1 $RUN/LOCKSCREEN)"; exit 7; }
[ -e $RUN/HOT ] && exit 3; exit $rc
