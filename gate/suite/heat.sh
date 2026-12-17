#!/bin/bash
# gate suite/heat.sh: runs for the whole gate (background). Every 2 s the big-cluster temperature from the console;
# >= 86 C once, or >= 80 C for 20 s: writes $RUN/HOT (every suite stops at its next step) and exits 3.
# Writes results/heat.json {max, hot_stop} on every new peak and at the end ($RUN/DONE).
. "$GATE/lib/common.sh"; max=0; h80=0; hot=false
w() { printf '{"max": %s, "hot_stop": %s}\n' $max $hot > $RUN/results/heat.json; }
w; while [ ! -e $RUN/DONE ]; do sleep 2; L=$(cat $PB/logs/current)
 t=$(bigt); [ -n "$t" ] || continue; now=$(date +%s)
 awk -v t="$t" -v m="$max" 'BEGIN{exit !(t>m)}' && { max=$t; w; }
 s=0; awk -v t="$t" 'BEGIN{exit !(t>=86.0)}' && s=1
 if awk -v t="$t" 'BEGIN{exit !(t>=80.0)}'; then [ $h80 = 0 ] && h80=$now; [ $((now-h80)) -ge 20 ] && s=1; else h80=0; fi
 [ $s = 1 ] && { hot=true; w; mk "HOT $t: stop"; touch $RUN/HOT; exit 3; }
done; w
