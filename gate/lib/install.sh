#!/bin/bash
# gate lib/install.sh CHANNELDIR: put a channel's image on the named phone. One TWRP visit, one reboot:
#   protected partitions hashed before; USERDATA := CHANNELDIR/root.img if present (only the chunks that differ,
#   each read back, then the whole partition compared: VERIFY 0 differ); BOOT := CHANNELDIR/boot.img (~/s9/flash.sh:
#   read back, FLASH-VERIFIED); protected partitions hashed after (must be the same: PROT-SAME-AFTER); reboot.
# Writes ONLY BOOT and USERDATA. VENDOR, EFS, RADIO, RPMB, PARAM are never written (PARAM changes only by the
# bootloader's own write at reboot; it is reported, not compared). Refuses without the phone's lock held by the gate.
# On success prints INSTALL-OK and the first console line of the new boot (for suite/boot.sh).
# The root is written at the size it was staged (channel/fitroot.sh grows it to fill USERDATA then, so the MANIFEST's
# root_chunks_sha256 is what lands here); lib/phonehashes.py refuses one that would reach USERDATA's last 64 MiB (TOO-BIG).
# Refused between 21:00 and 08:00 Europe/Dublin (QUIET-HOURS, exit 10) unless GATE_OWNER_DRIVING=1 (lib/quiet-hours.sh).
# Once SpringBoard is up the motor is stilled (common.sh quiet_motor) before any button is pressed; GATE_HAPTICS=1 leaves it.
set -u; GATE_QUIET_AT_SOURCE=0; . "$GATE/lib/common.sh"; CH=$1; HOLD=${GATE_HOLDER:-scion-gate}
quiet_hours install.sh || exit 10   # TWRP and the boot vibrate the phone: not at night (lib/quiet-hours.sh)
head -1 $LOCK | grep -q "^HELD by .*$HOLD" || { echo "NO-LOCK: $LOCK top line is not held by $HOLD"; exit 1; }
[ -e $PB/PUSH.lock ] && { echo "PUSH.lock exists"; exit 1; }
A=$ADB; export ADB ANDROID_SERIAL=$SERIAL
if [ "$($A get-state 2>/dev/null)" != recovery ]; then $C return; fi
for i in $(seq 1 90); do [ "$($A get-state 2>/dev/null)" = recovery ] && break; sleep 2; done
[ "$($A get-state)" = recovery ] && [ "$($A get-serialno)" = $SERIAL ] || { echo NO-RECOVERY; exit 1; }
. $GATE/lib/usb.sh; usb_pin   # this phone's mini USB port, by its serial (suite/conwatch.sh re-enumerates only that one)
sleep 3; for k in tw_action_vibrate tw_button_vibrate tw_keyboard_vibrate; do $A shell twrp set $k 0 >/dev/null; done
prot() { $A shell 'for p in BOTA0 BOTA1 EFS PARAM UP_PARAM KEYSTORAGE BOTA2 DTB DTBO RECOVERY RADIO NAD_REFER PERSISTENT MISC STEADY DQMDBG CPEFS OMR HIDDEN CP_DEBUG VENDOR; do echo "$p $(sha256sum /dev/block/by-name/$p | cut -c1-16)"; done' | tr -d '\r'; }
prot > $RUN/prot-before.txt
if [ -e $CH/root.img ]; then
 rm -f $CH/root.img.hashes   # a stale one from a stopped run must not drive a push the check below refused
 python3 $GATE/lib/phonehashes.py $CH/root.img | tail -2; [ ${PIPESTATUS[0]} = 0 ] || { echo "HASHES-FAILED: nothing written"; exit 1; }
 echo "push of $CH/root.img since $(date -u +%FT%TZ) (gate), pid $$" > $PB/PUSH.lock
 python3 ~/s9/agents/ios27-phone-gpu/root-sync-resume.py push $CH/root.img 2>&1 | tail -4
 [ ${PIPESTATUS[0]} = 0 ] || { echo "PUSH-FAILED (PUSH.lock KEPT: nothing may reboot the phone until a person looks)"; exit 1; }
 python3 $GATE/lib/phonehashes.py $CH/root.img --verify | tail -1; [ ${PIPESTATUS[0]} = 0 ] || { echo VERIFY-FAILED; exit 1; }
 rm -f $PB/PUSH.lock; rm -f $CH/root.img.hashes
fi
N=$(stat -f %z $CH/boot.img); want=$(shasum -a 256 $CH/boot.img | cut -c1-64)
have=$($A shell "head -c $N /dev/block/by-name/BOOT | sha256sum" | tr -d '\r' | cut -c1-64)
if [ "$have" = "$want" ]; then echo "BOOT already holds $CH/boot.img ($want): not written (no flash used)"
else ~/s9/flash.sh $CH/boot.img noreboot || { echo FLASH-FAILED; exit 1; }; echo "BOOT-FLASHED (count it: at most 3 BOOT flashes per phone per run day)"; fi
prot > $RUN/prot-after.txt
if diff <(grep -v '^PARAM ' $RUN/prot-before.txt) <(grep -v '^PARAM ' $RUN/prot-after.txt) >/dev/null; then echo PROT-SAME-AFTER; else echo PROT-CHANGED; diff $RUN/prot-before.txt $RUN/prot-after.txt; exit 1; fi
NL=$PB/logs/con-gate-$(basename $RUN)-$(date -u +%m%d-%H%M).log; echo $NL > $PB/logs/current; : > $NL
$A shell twrp reboot system; sleep 15; [ "$($A get-state 2>/dev/null)" = recovery ] && $A reboot
for i in $(seq 1 100); do sleep 3; grep -a -q -E "SWEET LIMITS: SpringBoard|SBMTLC\[[0-9]+ SpringBoard\]" $NL 2>/dev/null && break; done
L=$NL; quiet_motor boot
sleep 75; home; sleep 20; home
echo "INSTALL-OK log $NL"
