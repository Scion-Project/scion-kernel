#!/bin/bash
# gate host test of the gesture guard (lib/common.sh Cs/screenok/lockgest; Linux CI and the mini): a fake phone whose
# console is a file and whose "usb shot" is a made-up picture (PPM: Home = an icon grid, lock screen = a big clock and the
# Camera/torch buttons, an app = list rows). 18 Dec: backboardd restarted by hand left a phone on the lock screen and the
# Home-page swipe "touch 850 500 150 500 120" opened the Camera. A "touch" must reach the console only after a shot
# showed Home, with nothing since that can lock the phone; the lock screen must stop it (exit 7) and stop every later
# step. Broken variant: a Cs without the guard must FAIL the lock-screen case.
set -u; G=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); fails=0
SWIPE="touch 850 500 150 500 120"
ck() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails+1)); fi; }
python3 - $T <<'PY'
import sys
T = sys.argv[1]
def ppm(path, f):
    with open(path, 'wb') as o:
        o.write(b'P6 135 300 255\n' + bytes(c for y in range(300) for x in range(135) for c in f(x, y)))
wall = lambda k: (lambda x, y: tuple(int(c * k) for c in (120 + y // 4, 110 + x // 3, 170 - y // 5)))
icons = lambda bg: (lambda x, y: (235, 235, 235) if (x % 34) in range(6, 26) and (y % 40) in range(8, 30) and 40 < y < 260 else bg(x, y))
def clock(digits, bg):   # a big clock (seven-segment-ish bars per digit), a date line, the torch and Camera buttons
    def f(x, y):
        for i, d in enumerate(digits):
            x0 = 18 + i * 26 + (8 if i > 1 else 0)
            if 40 <= y < 95 and x0 <= x < x0 + 20:
                segs = [(40, 46, True), (64, 70, d % 2 == 0), (89, 95, d % 3 != 1)]
                if any(a <= y < b and on for a, b, on in segs) or (x < x0 + 5 and (y < 70 or d % 4)) or (x >= x0 + 15 and (y >= 64 or d % 5)):
                    return (245, 245, 245)
        if 30 <= y < 35 and 40 <= x < 95:
            return (220, 220, 220)
        if 268 <= y < 288 and (8 <= x < 28 or 107 <= x < 127):
            return (60, 60, 60) if (x - 18) ** 2 + (y - 278) ** 2 < 100 or (x - 117) ** 2 + (y - 278) ** 2 < 100 else bg(x, y)
        return bg(x, y)
    return f
rows = lambda x, y: (250, 250, 250) if (y % 30) > 1 else (200, 200, 205)
app = lambda x, y: (20, 20, 20) if 60 < y < 75 and 10 < x < 70 else (120, 120, 125) if (y % 30) in (14, 15) and 15 < x < 110 else rows(x, y)
ppm(T + '/home-ref.ppm', icons(wall(1.0))); ppm(T + '/home-shot.ppm', icons(wall(0.4)))      # the dynamic wallpaper darkened
ppm(T + '/lock-ref.ppm', clock((1, 2, 3, 6), wall(1.0))); ppm(T + '/lock-shot.ppm', clock((1, 2, 4, 1), wall(0.5)))  # 12:36 vs 12:41
ppm(T + '/app-shot.ppm', app)
PY
# a fake gate: phone "fake", its console a file (con.sh appends "usb> CMD" and records CMD in sent.txt), its shot a copy of $PIC
mkgate() { rm -rf $T/g $T/pb $T/run; mkdir -p $T/pb/logs $T/run; cp -r $G $T/g; mkdir -p $T/g/baseline/refs/fake/night
 echo "PHONE=fake; SERIAL=f00; LOCK=/dev/null; PB=$T/pb; ADB=true" > $T/g/phones/fake.conf
 cp $T/home-ref.ppm $T/g/baseline/refs/fake/home.png; cp $T/lock-ref.ppm $T/g/baseline/refs/fake/night/lock.png
 echo $T/pb/logs/a.log > $T/pb/logs/current; echo "00:00:00 cpufreq_gov: 1 s" > $T/pb/logs/a.log; : > $T/pb/sent.txt
 printf '#!/bin/bash\necho "00:00:01 usb> $1" >> %s/pb/logs/a.log; echo "$1" >> %s/pb/sent.txt\n' $T $T > $T/pb/con.sh
 printf '#!/bin/bash\ncp "$PIC" "$1"\n' > $T/pb/shot.sh; chmod +x $T/pb/con.sh $T/pb/shot.sh
 mkdir -p $T/pb/.gate-lastshot; }   # a directory: shot()'s 30 s spacing between usb shots does not apply to fake shots
# go 'commands' PIC: the commands with common.sh sourced, the shot showing PIC; rc in $T/rc, output in $T/out
go() { ( export GATE=$T/g PHONE=fake RUN=$T/run PIC=$T/$2.ppm SCREEN_IDLE_S=${IDLE:-120}; . $T/g/lib/common.sh; eval "$1" ) > $T/out 2>/dev/null; echo $? > $T/rc; }
sent() { grep -c -x -F "$1" $T/pb/sent.txt; }
rc() { cat $T/rc; }

mkgate; go "Cs '$SWIPE' 0" lock-shot
ck 'no stamp, the shot is the lock screen: the swipe is not sent, LOCK-SCREEN-STOP, exit 7' "[ \$(sent '$SWIPE') = 0 ] && [ \$(rc) = 7 ] && grep -q LOCK-SCREEN-STOP $T/out && [ -s $T/run/LOCKSCREEN ]"
go "Cs 'button menu' 0" home-shot
ck 'after a LOCK-SCREEN-STOP every later step stops (even a button), exit 7' "[ \$(sent 'button menu') = 0 ] && [ \$(rc) = 7 ]"
mkgate; go "Cs '$SWIPE' 0" home-shot
ck 'no stamp, the shot is Home (on a darker wallpaper): the swipe is sent' "[ \$(sent '$SWIPE') = 1 ] && [ \$(rc) = 0 ] && grep -q ' home ' $T/run/.screen"
mkgate; go "Cs '$SWIPE' 0" app-shot
ck 'no stamp, the shot is neither Home nor the lock screen: not sent, UNLOCK-UNPROVEN, exit 8' "[ \$(sent '$SWIPE') = 0 ] && [ \$(rc) = 8 ] && grep -q UNLOCK-UNPROVEN $T/out"
mkgate; go "screenok h; Cs '$SWIPE' 0; Cs 'touch 848 600' 0; Cs 'touch 500 800 500 300 100' 0" home-shot
ck 'Home seen once: the swipe, an app opened from Home and a scroll in it are all sent (one shot)' "[ \$(wc -l < $T/pb/sent.txt) = 3 ] && [ \$(rc) = 0 ] && [ \$(ls $T/run/shots | grep -c png) = 1 ]"
# the 18 Dec case: Home seen, then backboardd restarted (the console shows it): the next swipe needs a new shot, which shows the lock screen
mkgate; go "screenok h; echo '00:00:05 exec backboardd' >> \$L; PIC=$T/lock-shot.ppm; Cs '$SWIPE' 0" home-shot
ck '18 Dec: Home seen, then "exec backboardd" in the console: a new shot, the lock screen, the swipe is not sent' "[ \$(sent '$SWIPE') = 0 ] && [ \$(rc) = 7 ]"
for ev in 'exec SpringBoard' 'MTL2[412 SpringBoard]: device Mali-G72 MP18 (mali-metal) in 493 ms' 'fade-off: display off (28) sent' 'SWEET FB: display off'; do
 mkgate; go "screenok h; echo '00:00:05 $ev' >> \$L; PIC=$T/lock-shot.ppm; Cs '$SWIPE' 0" home-shot
 ck "Home seen, then \"$ev\": the swipe is not sent" "[ \$(sent '$SWIPE') = 0 ] && [ \$(rc) = 7 ]"; done
mkgate; go "screenok h; Cs 'button lock' 0; Cs 'button lock' 0; PIC=$T/lock-shot.ppm; Cs '$SWIPE' 0" home-shot
ck 'Home seen, then two lock presses: the swipe is not sent' "[ \$(sent '$SWIPE') = 0 ] && [ \$(rc) = 7 ]"
mkgate; IDLE=1 go "screenok h; sleep 3; PIC=$T/lock-shot.ppm; Cs '$SWIPE' 0" home-shot
ck 'Home seen, then no command for longer than SCREEN_IDLE_S (auto-lock): a new shot, the swipe is not sent' "[ \$(sent '$SWIPE') = 0 ] && [ \$(rc) = 7 ]"
mkgate; go "screenok h; Cs 'button lock' 0; Cs 'button lock' 0; lockgest cc-pull-topright 0; Cs 'button menu' 0; Cs 'button home' 0; Cs 'button menu' 0; Cs 'button menu' 0; screenok h2; Cs '$SWIPE' 0" home-shot
ck 'the lock leg: a named lock-screen gesture goes without a shot; the swipe after it goes only after a new Home shot' "[ \$(sent 'touch 910 10 910 450 300') = 1 ] && [ \$(sent '$SWIPE') = 1 ] && [ \$(rc) = 0 ] && [ \$(ls $T/run/shots | grep -c png) = 2 ]"
mkgate; go "lockgest camera 0" lock-shot
ck 'a lock-screen gesture not in LOCK_GESTURES is refused (exit 9)' "[ ! -s $T/pb/sent.txt ] && [ \$(rc) = 9 ]"
mkgate; go "LOCK_GESTURES='swipe=$SWIPE'; lockgest swipe 0" lock-shot
ck 'a horizontal swipe put into LOCK_GESTURES is still refused (lgsafe)' "[ ! -s $T/pb/sent.txt ] && [ \$(rc) = 9 ]"
# the table itself: vertical moves or holds, every point above y 850 (no tap, no Camera/torch corner, no bottom-edge swipe)
tb=$( ( export GATE=$G PHONE=fake RUN=$T/run; L=/dev/null; eval "$(sed -n -e '/^LOCK_GESTURES=/p' -e '/^lgsafe()/,/}; }$/p' $G/lib/common.sh)"; bad=; IFS='|' read -ra g <<< "$LOCK_GESTURES"
 for c in "${g[@]}"; do lgsafe "${c#*=}" || bad="$bad ${c%%=*}"; done
 for c in "$SWIPE" 'touch 150 500 850 500 120' 'touch 850 950' 'touch 150 950' 'touch 750 720' 'touch 850 950 850 950 900' 'touch 500 990 500 400 200' 'button lock'; do lgsafe "$c" && bad="$bad [$c]"; done; echo "n=${#g[@]} bad=$bad" ) )
ck "LOCK_GESTURES: all vertical moves or holds above y 850; horizontal swipes, plain taps, bottom corners and the bottom edge refused ($tb)" "echo '$tb' | grep -q 'bad=\$'"
# every lockgest a suite uses is in the table; no suite sends a console "touch" except through Cs (or lockgest)
un=$(grep -h -o -E 'lockgest [a-z-]+|lock:[a-z-]+' $G/suite/*.sh | sed -E 's/^(lockgest |lock:)//' | sort -u | while read -r n; do grep -q "[='|]$n=touch" $G/lib/common.sh || echo $n; done)
ck "every lock-screen gesture the suites name is in LOCK_GESTURES (${un:-all})" "[ -z '$un' ]"
dr=$(grep -n -E '(\$C|con\.sh)[" ]+"?touch' $G/suite/*.sh $G/gate.sh $G/lib/*.sh | grep -v 'lockgest()' || true)
ck 'no suite sends "touch" to the console directly (only Cs and lockgest)' "[ -z \"\$dr\" ]"
# broken variant: Cs without the guard must fail the lock-screen case
mkgate; sed -i.b 's/^Cs() { alive; case "\$1" in touch\*)/Cs() { alive; case "$1" in NEVER*)/' $T/g/lib/common.sh; go "Cs '$SWIPE' 0" lock-shot
ck 'broken variant (Cs without the guard) sends the swipe to the lock screen: caught' "[ \$(sent '$SWIPE') = 1 ]"
rm -rf $T; echo "gesture_guard_test: $fails failed"; exit $((fails > 0))
