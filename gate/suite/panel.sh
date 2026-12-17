#!/bin/bash
# gate suite/panel.sh FIRSTLINE: the panel's gamma is really sent (s6e3ha8, sk #767 + xnu #153). Gamma changes what the
# panel shows, not the framebuffer, so shots cannot see it; the kernel's own account can:
#   boot: the MTP read (C8) succeeded ("MTP (C8):"; no "no MTP", no failed "read C8..." line) and brightness goes by
#         "gamma and AOR", with at least one "brightness N sent (gamma ..." (the CA rows sent);
#   readback: kern.hakios.panel_readback=L at 255, 128 and 20 must log "CA the same as row; B1 the same" for each (the
#         panel's own CA/B1 read back after the set). Volatile DSI writes only; brightness put back after.
# -> results/panel.json. On an image without the fix the boot half fails (the stable baseline's known fail).
. "$GATE/lib/common.sh"; A=${1:-1}
B=$(tail -n +$A $L | grep -a "s6e3ha8: " | cut -c1-260)
mtp=$(echo "$B" | grep -c "s6e3ha8: MTP (C8):"); nomtp=$(echo "$B" | grep -c "s6e3ha8: no MTP")
rdfail=$(echo "$B" | grep -c -E "s6e3ha8: read C8(\+0)? \(34 bytes\):"); bygamma=$(echo "$B" | grep -c "s6e3ha8: brightness by gamma and AOR")
casent=$(echo "$B" | grep -c -E "s6e3ha8: brightness [0-9]+:? sent \((gamma|the row of)")
rec=$(echo "$B" | grep -a -m1 -E "s6e3ha8: read C8(\+0)? \(34 bytes\) in [0-9]+ tries" | sed 's/^[0-9:]* //')
was=$(x "sysctl -n kern.hakios.brightness" | tr -d '\r' | grep -a -E "^[[:space:]]*[0-9]+[[:space:]]*$" | tr -dc '0-9\n' | head -1)
rb=""; rbok=0
for lv in 255 128 20; do a=$(( $(lnow)+1 )); x "sysctl kern.hakios.panel_readback=$lv" > /dev/null; sleep 2
 l=$(tail -n +$a $L | grep -a "s6e3ha8: readback at brightness $lv:" | tail -1 | sed 's/^[0-9:]* s6e3ha8: //' | cut -c1-160)
 echo "$l" | grep -q "CA the same as row; B1 the same" && rbok=$((rbok+1)); rb="$rb${rb:+ | }${l:-L$lv: no readback line}"; done
[ -n "$was" ] && x "sysctl kern.hakios.brightness=$was" > /dev/null
ok=false; [ $mtp -ge 1 ] && [ $nomtp -eq 0 ] && [ $rdfail -eq 0 ] && [ $bygamma -ge 1 ] && [ $casent -ge 1 ] && [ $rbok -eq 3 ] && ok=true
d="boot: MTP (C8) $mtp, no MTP $nomtp, failed C8 reads $rdfail, by gamma $bygamma, gamma rows sent $casent${rec:+ ($rec)}; readback $rbok/3: $rb"
python3 -c "import json,sys; json.dump(dict(ok=$( $ok && echo True || echo False ), detail=sys.argv[1], mtp=$mtp, no_mtp=$nomtp, read_fail=$rdfail, by_gamma=$bygamma, ca_sent=$casent, readback_ok=$rbok, brightness_restored='$was'), open('$RUN/results/panel.json','w'))" "$d"
cat $RUN/results/panel.json
