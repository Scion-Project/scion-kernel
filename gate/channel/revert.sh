#!/bin/bash
# gate channel/revert.sh p1|p2: put the phone back on ~/s9/channels/stable in one command. BOOT + USERDATA only, each
# read back (lib/install.sh: FLASH-VERIFIED, VERIFY 0 differ, protected partitions the same), one reboot, then waits for
# backboardd's proof. Refused between 21:00 and 08:00 Europe/Dublin unless GATE_OWNER_DRIVING=1 (lib/quiet-hours.sh).
# Needs the phone's lock held by the caller (GATE_HOLDER = the holder's name in the lock line).
set -u; G=$(cd "$(dirname "$0")/.." && pwd); . $G/lib/quiet-hours.sh; quiet_hours revert.sh || exit 10   # not at night
export GATE=$G PHONE=$1 RUN=$HOME/s9/channels/runs/revert-$1-$(date -u +%m%d%H%M)
mkdir -p $RUN; S=$HOME/s9/channels/stable; [ -f $S/MANIFEST ] || { echo "no stable channel"; exit 1; }
echo "reverting $PHONE to $(grep -m1 '^name=' $S/MANIFEST | cut -d= -f2)"
bash $G/lib/install.sh $S | tee $RUN/install.out | tail -4; grep -q INSTALL-OK $RUN/install.out || { echo REVERT-FAILED; exit 1; }
. $G/phones/$PHONE.conf; L=$(cat $PB/logs/current)
for i in $(seq 1 60); do grep -a -q "backboardd\]: native-metal: this launch is proven" $L && break; sleep 5; done
grep -a -q "backboardd\]: native-metal: this launch is proven" $L && echo "REVERTED: backboardd proven ($L)" || { echo "REVERTED but backboardd not proven yet ($L)"; exit 1; }
