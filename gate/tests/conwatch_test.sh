#!/bin/bash
# gate host test of suite/conwatch.sh (Linux CI and the mini): a fake phone whose console goes silent. The stub
# re-enumeration either brings lines back (a console stall: reported, run goes on) or not (a hang: exit 5). Broken
# variant: a watcher that calls every silence a hang (the pre-17-Dec reading) must fail the stall case.
set -u; G=$(cd "$(dirname "$0")/.." && pwd); T=$(mktemp -d); fails=0
mk() { rm -rf $T/g $T/pb; mkdir -p $T/pb/logs; cp -r $G $T/g; echo "PHONE=fake; SERIAL=f00; LOCK=/dev/null; PB=$T/pb; ADB=true" > $T/g/phones/fake.conf
 echo $T/pb/logs/a.log > $T/pb/logs/current; echo "00:00:00 x" > $T/pb/logs/a.log
 printf 'usb_loc(){ echo 0x01100000; }\nusb_reenum(){ [ "$MODE" = stall ] && echo "00:00:09 [usb: 123 bytes of the log lost]" >> $(cat $PB/logs/current); echo "reenumerate 0x0"; }\n' > $T/g/lib/usb.sh; }
go() { local mode=$1 R=$T/run-$1; rm -rf $R; mkdir -p $R; ( export MODE=$mode GATE=$T/g PHONE=fake RUN=$R CONWATCH_S=4 CONWATCH_WAIT=2
  ( sleep 14; touch $R/DONE ) & sp=$!; $(command -v timeout >/dev/null && echo timeout 40) bash $T/g/suite/conwatch.sh >/dev/null 2>&1; echo $? > $R/rc
  kill $sp 2>/dev/null; wait 2>/dev/null ); }
ck() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails+1)); fi; }
mk; go stall; ck 'stall: re-enumeration brings lines back -> a stall, not a hang, the watch goes on' \
 "grep -q '\"lost\": \"123\"' $T/run-stall/results/console.json && grep -q '\"hang\": null' $T/run-stall/results/console.json && [ \$(cat $T/run-stall/rc) = 0 ]"
go hang; ck 'hang: still silent after the re-enumeration -> HANG, exit 5' "grep -q '\"hang\": {' $T/run-hang/results/console.json && [ \$(cat $T/run-hang/rc) = 5 ]"
mk; sed -i.b 's/if \[ "\$n" != "\$n0" \]; then lost=/if false; then lost=/' $T/g/suite/conwatch.sh; go stall
ck 'broken variant (every silence a hang) FAILS the stall case' "! grep -q '\"hang\": null' $T/run-stall/results/console.json"
rm -rf $T; echo "conwatch_test: $fails failed"; exit $((fails > 0))
