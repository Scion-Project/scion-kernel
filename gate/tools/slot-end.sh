#!/bin/bash
# gate tools/slot-end.sh p1|p2 [WHY]: end of a phone slot (any agent, gate or not): the display dark (lib/common.sh
# screen_dark: nothing sent if the kernel's last display line says dark, else Power until it does, at most 3 presses).
# Prints SCREEN-DARK (exit 0) or SCREEN-LIT (exit 1: say so in the lock's HELD-END line). Console only; no gesture.
set -u; G=$(cd "$(dirname "$0")/.." && pwd); export GATE=$G PHONE=${1:?p1|p2} RUN=${RUN:-$HOME/s9/channels/runs/slot-end-$1}
mkdir -p $RUN; GATE_QUIET_AT_SOURCE=0; . $G/lib/common.sh; screen_dark ${2:-slot-end}
