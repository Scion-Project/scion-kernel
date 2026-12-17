#!/bin/bash
# gate suite/boot.sh FIRSTLINE: boot proven and every Metal client native, from the boot's first console line:
# backboardd "this launch is proven", SpringBoard on mali-metal, no process on the bridge (a device line without
# "(mali-metal)") and no marker in /var/local/mtl2-native-refused beyond allow/native-markers.allow -> results/boot.json.
. "$GATE/lib/common.sh"; A=${1:-1}
for i in $(seq 1 84); do tail -n +$A $L | grep -a -q "backboardd\]: native-metal: this launch is proven" && break; sleep 5; done
sleep 20; mk "markers: $(x 'ls /var/local/mtl2-native-refused' | grep -v 'rc=' | tr '\n' ' ')"
MK=$(grep -a "markers:" $M | tail -1 | cut -d: -f4-)
py analyze.py boot $L $A 0 $GATE/allow/native-markers.allow "$MK" > $RUN/results/boot.json; cat $RUN/results/boot.json | head -12
