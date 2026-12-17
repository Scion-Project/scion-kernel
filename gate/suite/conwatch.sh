#!/bin/bash
# gate suite/conwatch.sh: runs for the whole gate (background, like heat.sh). The phone's console log normally grows
# every 1-7 s (cpufreq_gov, sensor hub; longest gap in six phone 1 logs of 17 Dec: 7 s, dark locks included). After
# CONWATCH_S (60) s with no new line it re-enumerates THIS phone's USB port (lib/usb.sh: the port pinned to its serial;
# host side only) and waits 30 s: lines again = a CONSOLE STALL (the 17 Dec one: phone alive, console dead both ways, cured by
# a re-enumeration, "[usb: N bytes of the log lost]"), not a hang; still silent = HANG. results/console.json
# {stalls: [{at, loc, lost}], hang: null | {at, detail}}; report.py: a hang FAILs, stalls are reported.
. "$GATE/lib/common.sh"; . "$GATE/lib/usb.sh"; S=${CONWATCH_S:-60}; st=(); hang=null
w() { python3 -c "import json,sys;print(json.dumps(dict(stalls=[dict(zip(('at','loc','lost'),s.split('|'))) for s in sys.argv[2:] if s],hang=json.loads(sys.argv[1]))))" "$hang" "${st[@]}" > $RUN/results/console.json; }
w; n0=-1; t0=$(date +%s)
while [ ! -e $RUN/DONE ] && [ ! -e $RUN/HOT ]; do sleep 5; L=$(cat $PB/logs/current); n=$(wc -c < $L | tr -d ' ')
 [ "$n" != "$n0" ] && { n0=$n; t0=$(date +%s); continue; }
 [ $(( $(date +%s) - t0 )) -lt $S ] && continue
 at=$(date -u +%T); mk "CONSOLE silent ${S}s at $at: re-enumerating ${SERIAL}'s USB port"; r=$(usb_reenum 2>&1 | tr '\n' ' '); mk "reenum: $r"
 sleep ${CONWATCH_WAIT:-30}; L=$(cat $PB/logs/current); n=$(wc -c < $L | tr -d ' ')
 if [ "$n" != "$n0" ]; then lost=$(tail -c $((n - n0)) $L | grep -a -oE 'usb: [0-9]+ bytes of the log lost' | head -1 | grep -oE '[0-9]+')
  st+=("$at|$(usb_loc)|${lost:-0}"); mk "CONSOLE STALL at $at cleared by re-enumeration (${lost:-0} bytes lost): not a hang"; w; n0=$n; t0=$(date +%s)
 else hang="{\"at\": \"$at\", \"detail\": \"console silent ${S}s and still silent ${CONWATCH_WAIT:-30} s after a USB re-enumeration ($r)\"}"; mk "HANG at $at: $r"; w; exit 5; fi
done; w
