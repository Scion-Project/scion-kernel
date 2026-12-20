#!/bin/bash
# gate host test of "every slot ends with the display dark" (Linux CI and the mini; no phone): lib/common.sh screen_dark
# on a fake phone whose console is a file; con.sh answers "button lock" by toggling the display and logging the kernel's
# line (fade-off on/off), or by nothing (a wedged display path). Cases: already dark (nothing sent), lit (one press),
# not known (a press that lit it is pressed again), no answer (3 presses, SCREEN-LIT, rc 1); tools/slot-end.sh and
# gate.sh's exit trap call it. Broken variants: a screen_dark that always presses once, and one that never checks the
# state first, must FAIL.
set -u; G=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); fails=0
ck() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails+1)); fi; }
# mkphone STATE LASTLINE: STATE lit|dark|dead (dead: presses do nothing); LASTLINE the log's last display line ('' none)
mkphone() { rm -rf $T/g $T/pb $T/run; mkdir -p $T/pb/logs $T/run; cp -r ${GSRC:-$G} $T/g
 echo "PHONE=fake; SERIAL=f00; LOCK=/dev/null; PB=$T/pb; ADB=true" > $T/g/phones/fake.conf
 echo $T/pb/logs/a.log > $T/pb/logs/current; printf '%s\n' "00:00:00 cpufreq_gov: 1 s" ${2:+"$2"} > $T/pb/logs/a.log
 : > $T/pb/sent.txt; echo $1 > $T/pb/disp
 cat > $T/pb/con.sh <<EOS
#!/bin/bash
L=\$(cat $T/pb/logs/current); echo "00:00:01 usb> \$1" >> \$L; echo "\$1" >> $T/pb/sent.txt
if [ "\$1" = "button lock" ]; then case \$(cat $T/pb/disp) in
 lit) echo dark > $T/pb/disp; echo "00:00:02 fade-off: display off (28) sent" >> \$L;;
 dark) echo lit > $T/pb/disp; echo "00:00:02 fade-off: display on (29) sent 300 ms after the Power press" >> \$L;; esac; fi
EOS
 chmod +x $T/pb/con.sh; }
go() { ( export GATE=$T/g PHONE=fake RUN=$T/run GATE_QUIET_AT_SOURCE=0; . $T/g/lib/common.sh; eval "$1" ) > $T/out 2>&1; echo $? > $T/rc; }
presses() { grep -c -x 'button lock' $T/pb/sent.txt; }
DK='00:00:00 fade-off: display off (28) sent'; LT='00:00:00 SWEET FB: display on'
run_all() {
mkphone dark "$DK"; go "screen_dark t"
ck 'already dark: nothing sent, SCREEN-DARK' "[ \$(presses) = 0 ] && [ \$(cat $T/rc) = 0 ] && grep -q 'SCREEN-DARK t: already dark' $T/run/marks.txt"
mkphone lit "$LT"; go "screen_dark t"
ck 'lit: one press, dark, SCREEN-DARK' "[ \$(presses) = 1 ] && [ \$(cat $T/pb/disp) = dark ] && [ \$(cat $T/rc) = 0 ]"
mkphone dark ""; go "screen_dark t"
ck 'not known and in fact dark: the press lit it, pressed again, dark' "[ \$(presses) = 2 ] && [ \$(cat $T/pb/disp) = dark ] && [ \$(cat $T/rc) = 0 ]"
mkphone dead "$LT"; go "screen_dark t"
ck 'presses do nothing: 3 presses, SCREEN-LIT, rc 1' "[ \$(presses) = 3 ] && [ \$(cat $T/rc) = 1 ] && grep -q 'SCREEN-LIT t' $T/run/marks.txt"
mkphone lit "$LT"; ( export RUN=$T/run; PH=fake; bash $T/g/tools/slot-end.sh fake x ) > $T/out 2>&1
ck 'tools/slot-end.sh: dark, prints SCREEN-DARK' "grep -q SCREEN-DARK $T/out && [ \$(cat $T/pb/disp) = dark ]"
ck "gate.sh: screen_dark on exit (trap)" "grep -q \"trap .*screen_dark gate-end.* EXIT\" $T/g/gate.sh"
}
run_all; good=$fails
# broken variants (each must FAIL at least one case)
bv() { rm -rf $T/bv; cp -r $G $T/bv; python3 - $T/bv/lib/common.sh "$1" "$2" <<'PY'
import sys; p, a, b = sys.argv[1:]; s = open(p).read(); assert a in s, a; open(p, 'w').write(s.replace(a, b, 1))
PY
 local f0=$fails; GSRC=$T/bv run_all > $T/bv.out; if [ $fails -gt $f0 ]; then echo "ok   broken variant caught: $3"; fails=$f0
 else echo "FAIL broken variant NOT caught: $3"; fails=$((f0+1)); fi; }
bv 'for n in 1 2 3; do' 'for n in 1; do' "one press only"
bv '[ "$st" = dark ] && { mk' '[ "$st" = never ] && { mk' "no state check before pressing"
[ $good = 0 ] || echo "$good case(s) failed before the broken variants"
echo "screen_dark_test: $fails failure(s)"; rm -rf $T; [ $fails = 0 ]
