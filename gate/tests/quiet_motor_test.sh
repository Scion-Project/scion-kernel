#!/bin/bash
# gate host test of "test phones stay silent, the motor included" (Linux CI and the mini; no phone):
#  - lib/common.sh quiet_motor on a fake phone whose console is a file and whose dev shell is a fake (con.sh answers each
#    "sh ..." line from the phone's state: kern.hakios.haptics there or not, /dev/hakios-haptic's mode or none): the
#    commands sent in each case, what the phone is left with, the mark line; GATE_HAPTICS=1 sends nothing; the attach runs
#    once a boot; every line fits x's 118 characters.
#  - lib/install.sh and gate.sh quiet the motor after the boot they wait for, before any button press.
#  - tools/ios27/s9/cmdline-haptics.sh: a test image's haptics=1 becomes haptics=2, USER_IMAGE=1 keeps it.
#  - channel/stage.sh refuses an image that boots with haptics=1.
#  - quiet hours (lib/quiet-hours.sh): install.sh, revert.sh and gate.sh refuse 21:00-08:00 Europe/Dublin (GATE_NOW_HOUR
#    fakes the hour) unless GATE_OWNER_DRIVING=1; console-only commands still go.
# Broken variant: a quiet_motor that only chmods (no killall) must FAIL the fallback case.
set -u; G=$(cd "$(dirname "$0")/.." && pwd); R=$(cd "$G/.." && pwd); T=$(mktemp -d); fails=0
ck() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails+1)); fi; }
BOOT='00:00:00 SWEET LIMITS: SpringBoard 3 cores'
# the fake phone: state in $T/ph (sysctl: kern.hakios.haptics exists, its value inside; dev: /dev/hakios-haptic's mode;
# killed: audiomxd was killed). con.sh logs "usb> LINE", records LINE in sent.txt and, for "sh ...", answers as devsh does.
mkphone() { rm -rf $T/g $T/pb $T/run $T/ph; mkdir -p $T/pb/logs $T/run $T/ph; cp -r $G $T/g
 echo "PHONE=fake; SERIAL=f00; LOCK=/dev/null; PB=$T/pb; ADB=true" > $T/g/phones/fake.conf
 echo $T/pb/logs/a.log > $T/pb/logs/current; printf '%s\n' "00:00:00 cpufreq_gov: 1 s" "${2-$BOOT}" > $T/pb/logs/a.log; : > $T/pb/sent.txt
 for kv in $1; do echo "${kv#*=}" > $T/ph/${kv%%=*}; done
 cat > $T/pb/con.sh <<EOS
#!/bin/bash
L=\$(cat $T/pb/logs/current); P=$T/ph; echo "00:00:01 usb> \$1" >> \$L; echo "\$1" >> $T/pb/sent.txt
say() { echo "00:00:01 sh| \$1" >> \$L; }
case "\$1" in
 "sh sysctl -w kern.hakios.haptics=0"*) if [ -e \$P/sysctl ]; then echo 0 > \$P/sysctl; say QM=sysctl; say "rc=0 (0.1 s)"; else say "rc=1 (0.1 s)"; fi;;
 "sh [ -e /dev/hakios-haptic ]"*) if [ -e \$P/dev ]; then [ "\$(cat \$P/dev)" = 000 ] && m=c--------- || m=crw-rw-rw-
   say "\$m  1 root  wheel   31,   0 Dec 18 20:00 /dev/hakios-haptic"; else say QM=none; fi; say "rc=0 (0.1 s)";;
 "sh chmod 000 /dev/hakios-haptic && killall audiomxd; ls -l /dev/hakios-haptic") echo 000 > \$P/dev; touch \$P/killed
   say "c---------  1 root  wheel   31,   0 Dec 18 20:00 /dev/hakios-haptic"; say "rc=0 (0.2 s)";;
 "sh chmod 000 /dev/hakios-haptic"*) echo 000 > \$P/dev; say "c---------  1 root  wheel   31,   0 Dec 18 20:00 /dev/hakios-haptic"; say "rc=0 (0.1 s)";;
 sh\ *) say "rc=127 (0.0 s)";;
esac
EOS
 chmod +x $T/pb/con.sh; }
# go 'commands': the commands with common.sh sourced (its attach included unless NOATTACH=1); rc in $T/rc, stderr in $T/err
go() { ( export GATE=$T/g PHONE=fake RUN=$T/run; [ "${NOATTACH:-0}" = 1 ] && GATE_QUIET_AT_SOURCE=0; . $T/g/lib/common.sh; eval "$1" ) > $T/out 2> $T/err; echo $? > $T/rc; }
nsent() { grep -c '' $T/pb/sent.txt; }
sent() { grep -c -F -- "$1" $T/pb/sent.txt; }
marks() { cat $T/run/marks.txt 2>/dev/null; }

mkphone "sysctl=1 dev=666"; NOATTACH=1 go "quiet_motor test"
ck 'the sysctl there: one line, kern.hakios.haptics=0, nothing chmodded or killed' "[ \$(nsent) = 1 ] && [ \$(cat $T/ph/sysctl) = 0 ] && [ \$(cat $T/ph/dev) = 666 ] && [ ! -e $T/ph/killed ] && [ \$(cat $T/rc) = 0 ] && marks | grep -q 'QUIET-MOTOR test: kern.hakios.haptics=0'"
fallback_ok() { [ $(nsent) = 3 ] && [ $(sent 'chmod 000 /dev/hakios-haptic && killall audiomxd') = 1 ] && [ "$(cat $T/ph/dev)" = 000 ] && [ -e $T/ph/killed ] && [ "$(cat $T/rc)" = 0 ] && marks | grep -q 'chmod 000 /dev/hakios-haptic, killall audiomxd'; }
mkphone "dev=666"; NOATTACH=1 go "quiet_motor test"
ck 'no sysctl, /dev/hakios-haptic 0666: the sysctl tried, the mode read, then chmod 000 and killall audiomxd' fallback_ok
mkphone "dev=000"; NOATTACH=1 go "quiet_motor test"
ck 'no sysctl, already mode 000: no chmod, no killall' "[ \$(nsent) = 2 ] && [ \$(sent chmod) = 0 ] && [ ! -e $T/ph/killed ] && marks | grep -q 'already mode 000'"
mkphone ""; NOATTACH=1 go "quiet_motor test"
ck 'no sysctl, no /dev/hakios-haptic (a boot without haptics=): nothing to do, said' "[ \$(nsent) = 2 ] && [ \$(sent chmod) = 0 ] && marks | grep -q 'no /dev/hakios-haptic'"
mkphone "sysctl=1 dev=666"; NOATTACH=1 GATE_HAPTICS=1 go "quiet_motor test"
ck 'GATE_HAPTICS=1: nothing sent, the motor left, said' "[ \$(nsent) = 0 ] && [ \$(cat $T/ph/sysctl) = 1 ] && marks | grep -q 'GATE_HAPTICS=1'"
mkphone "sysctl=1"; GATE_HAPTICS=1 go "true"; go "true"
ck 'GATE_HAPTICS=1 for one leg does not stop the next attach of the same boot from quieting' "[ \$(sent kern.hakios.haptics=0) = 1 ] && [ \$(cat $T/ph/sysctl) = 0 ]"
mkphone "sysctl=1"; go "true"
ck 'attach (common.sh sourced) after a boot: quieted' "[ \$(sent kern.hakios.haptics=0) = 1 ] && marks | grep -q 'QUIET-MOTOR attach'"
go "true"
ck 'a second attach in the same boot: nothing sent' "[ \$(nsent) = 1 ]"
echo "$BOOT" >> $T/pb/logs/a.log; go "true"
ck 'SpringBoard started again (a new boot or a respawn): the next attach quiets again' "[ \$(nsent) = 2 ]"
mkphone "sysctl=1" ""; go "true"
ck 'no SpringBoard in this console log yet (phone not up): the attach sends nothing' "[ \$(nsent) = 0 ]"
mkphone "dev=666"; NOATTACH=1 go "quiet_motor a; quiet_motor b"
ck 'every line sent fits x (<= 118 characters after "sh ")' "! grep -q 'TOO LONG' $T/out && [ \$(awk 'length(\$0) > 121' $T/pb/sent.txt | wc -l) = 0 ] && [ \$(nsent) -ge 3 ]"
# broken variant: a quiet_motor without the killall (the running audiomxd keeps its open motor) must fail the fallback case
mkphone "dev=666"; sed -i.bak 's/chmod 000 \$QM_DEV \&\& killall audiomxd; ls -l \$QM_DEV/chmod 000 $QM_DEV; ls -l $QM_DEV/' $T/g/lib/common.sh; NOATTACH=1 go "quiet_motor test"
ck 'broken variant (chmod only, no killall: the running audiomxd keeps the motor open) FAILS the fallback case' "grep -q 'chmod 000 \\\$QM_DEV; ls' $T/g/lib/common.sh && ! fallback_ok"
# the boots the gate waits for: quiet_motor right after SpringBoard is seen, before the first button press
ins=$G/lib/install.sh
ck 'install.sh: common.sh sourced without the attach (the phone may be in TWRP), quiet_motor after its boot, before home' "grep -q 'GATE_QUIET_AT_SOURCE=0; . \"\$GATE/lib/common.sh\"' $ins && [ \$(grep -n '^L=\$NL; quiet_motor boot' $ins | cut -d: -f1) -lt \$(grep -n 'home; sleep 20; home' $ins | cut -d: -f1) ] && [ \$(grep -n 'quiet_motor boot' $ins | cut -d: -f1) -gt \$(grep -n 'SWEET LIMITS: SpringBoard' $ins | cut -d: -f1) ]"
ck 'gate.sh --installed: quiet_motor after its reboot, before home' "grep -q 'L=\$NL0; quiet_motor boot; sleep 75; home' $G/gate.sh"
ck 'channel/revert.sh boots through lib/install.sh (so it is quieted there)' "grep -q 'bash \$G/lib/install.sh' $G/channel/revert.sh"
# the image switch
CH=$R/tools/ios27/s9/cmdline-haptics.sh; RC=$(cat $R/tools/ios27/cmdline/starlte-rc.txt)
out=$($CH "$RC" 2>$T/e1); uout=$(USER_IMAGE=1 $CH "$RC" 2>$T/e2)
ck 'the S9 line (starlte-rc.txt has haptics=1): a test image gets haptics=2, nothing else changed, same length, said' "[ \"\$out\" = \"\${RC/haptics=1/haptics=2}\" ] && [ \${#out} = \${#RC} ] && grep -q 'haptics=1 -> haptics=2' $T/e1"
ck 'USER_IMAGE=1: the line kept (haptics=1, the motor), said' "[ \"\$uout\" = \"\$RC\" ] && grep -q 'USER_IMAGE=1' $T/e2"
ck 'every haptics=1 token (and 0x1) changed; haptics=10 and other words left' "[ \"\$($CH 'a=1 haptics=1 haptics=0x1 haptics=10 xhaptics=1 haptics=1' 2>/dev/null)\" = 'a=1 haptics=2 haptics=2 haptics=10 xhaptics=1 haptics=2' ]"
ck 'a line without haptics= or with haptics=2: unchanged, nothing said' "[ \"\$($CH 'torch=1 haptics=2' 2>$T/e3)\" = 'torch=1 haptics=2' ] && [ ! -s $T/e3 ]"
ck 'USER_IMAGE=yes is refused' "! USER_IMAGE=yes $CH 'haptics=1' >/dev/null 2>&1"
ck 'make-boot-image.sh runs every line through it (after the line is read, before it is packed)' "grep -q 'LINE=\$(\"\$T27/s9/cmdline-haptics.sh\" \"\$LINE\")' $R/tools/ios27/s9/make-boot-image.sh"
# stage.sh: an image that boots with haptics=1 is refused before anything is touched
mkdir -p $T/home; printf 'xxxx\0sbgl=0 sweetspeed=459114495 shub_hid=243 haptics=1 torch=1\0yyyy' > $T/b1.img; printf 'xxxx\0sbgl=0 sweetspeed=459114495 shub_hid=243 haptics=2 torch=1\0' > $T/b2.img
o1=$(SK_TREE=t HOME=$T/home bash $G/channel/stage.sh n $T/b1.img none sk xnu 2>&1); r1=$?
ck 'stage.sh refuses a boot image with haptics=1, ~/s9/channels untouched' "[ $r1 != 0 ] && echo \"\$o1\" | grep -q STAGE-REFUSED && [ ! -e $T/home/s9 ]"
o2=$(SK_TREE=t HOME=$T/home bash $G/channel/stage.sh n $T/b2.img none sk xnu 2>&1)
ck 'stage.sh takes a haptics=2 image past the check' "! echo \"\$o2\" | grep -q STAGE-REFUSED && [ -d $T/home/s9/channels/candidate ]"
# quiet hours: nothing that reboots or flashes between 21:00 and 08:00 Europe/Dublin unless GATE_OWNER_DRIVING=1
qh() { ( . $G/lib/quiet-hours.sh; quiet_hours test ) > $T/qh 2>&1; }
bad=; for h in 21 22 23 00 03 07; do GATE_NOW_HOUR=$h qh && bad="$bad $h"; done
ck 'quiet hours: 21:00-07:59 refused (21 22 23 00 03 07)' "[ -z '$bad' ] && grep -q QUIET-HOURS $T/qh"
bad=; for h in 08 09 12 18 20; do GATE_NOW_HOUR=$h qh || bad="$bad $h"; done
ck 'quiet hours: 08:00-20:59 allowed (08 09 12 18 20)' "[ -z '$bad' ]"
ck 'quiet hours: GATE_OWNER_DRIVING=1 at 22:00 allowed, said' "GATE_NOW_HOUR=22 GATE_OWNER_DRIVING=1 qh && grep -q GATE_OWNER_DRIVING $T/qh"
ck 'quiet hours: the real clock (TZ=Europe/Dublin date +%H) is read without an override' "( . $G/lib/quiet-hours.sh; quiet_hours test >/dev/null 2>&1; r=\$?; [ \$r = 0 ] || [ \$r = 10 ] )"
mkphone "dev=666"; ( export GATE=$T/g PHONE=fake RUN=$T/run GATE_NOW_HOUR=22; bash $T/g/lib/install.sh $T/ch ) > $T/out 2>&1; r=$?
ck 'install.sh at 22:00: QUIET-HOURS, exit 10, nothing sent to the console (no "return" to TWRP)' "[ $r = 10 ] && grep -q QUIET-HOURS $T/out && [ \$(nsent) = 0 ]"
( export GATE=$T/g PHONE=fake RUN=$T/run GATE_NOW_HOUR=12; bash $T/g/lib/install.sh $T/ch ) > $T/out 2>&1
ck 'install.sh at 12:00: past the quiet hours (stops at the lock check here)' "! grep -q QUIET-HOURS $T/out && grep -q NO-LOCK $T/out && [ \$(nsent) = 0 ]"
( export GATE=$T/g PHONE=fake RUN=$T/run GATE_NOW_HOUR=7 GATE_OWNER_DRIVING=1; bash $T/g/lib/install.sh $T/ch ) > $T/out 2>&1
ck 'install.sh at 07:00 with GATE_OWNER_DRIVING=1: allowed' "! grep -q 'QUIET-HOURS: 07:xx Europe/Dublin; ' $T/out && grep -q NO-LOCK $T/out"
mkdir -p $T/home2; ( HOME=$T/home2 GATE_NOW_HOUR=23 bash $T/g/channel/revert.sh fake ) > $T/out 2>&1; r=$?
ck 'channel/revert.sh at 23:00: QUIET-HOURS, exit 10, before anything (no run directory)' "[ $r = 10 ] && grep -q QUIET-HOURS $T/out && [ ! -e $T/home2/s9 ]"
mkdir -p $T/ch; echo name=t > $T/ch/MANIFEST; ( GATE_NOW_HOUR=2 bash $T/g/gate.sh --phone fake --channel $T/ch ) > $T/out 2>&1; r=$?
ck 'gate.sh at 02:00: QUIET-HOURS, exit 10, nothing sent' "[ $r = 10 ] && grep -q QUIET-HOURS $T/out && [ \$(nsent) = 0 ]"
mkphone "sysctl=1"; NOATTACH=1 GATE_NOW_HOUR=22 go "quiet_motor night"
ck 'console-only commands stay allowed at night: quiet_motor at 22:00 still stills the motor' "[ \$(cat $T/ph/sysctl) = 0 ]"
ck 'every gate helper that reboots or flashes checks the hour (install.sh, revert.sh, gate.sh: "reboot", "flash", "C return")' "[ \$(grep -l -E 'reboot\"|twrp reboot|flash\.sh|C return' $G/*.sh $G/lib/*.sh $G/channel/*.sh $G/suite/*.sh | wc -l) -ge 2 ] && for f in \$(grep -l -E 'reboot\"|twrp reboot|flash\.sh|C return' $G/*.sh $G/lib/*.sh $G/channel/*.sh $G/suite/*.sh); do grep -q 'quiet_hours ' \$f || { echo \"  no quiet_hours: \$f\"; false; }; done"
rm -rf $T; [ $fails = 0 ] && echo "PASS quiet_motor_test" || { echo "FAIL quiet_motor_test: $fails"; exit 1; }
