#!/bin/bash
# SPDX-License-Identifier: MIT-0
# 46-timebase.sh ROOT : the Pixel 10's counter told to the libraries that have Apple's 24 MHz built in (DEVICE=frankel only; the S9's
# cache pipeline does the same for its 26 MHz, steps 5c and 5d). docs/ios27/TIMEBASE.md has what goes wrong without it: every Swift
# sleep returns at once, so loops that poll spin (heat), and the audio clocks are off. On this phone it would be 38.4 against 24.
#   TIMEBASE_HZ=38400000   the counter's frequency, which the loader's first line prints ("CNTFRQ=", also on the panel). It is read from
#                          nowhere else: if the phone says another number, the root is made again with that one. 24000000: nothing to do.
# The stock cache is changed in place (its two names are one file). A cache already changed for this number is left alone, one changed for
# another number is refused. CNTFRQ_EL0 itself needs no change here (the S9's reads 0; this phone's firmware sets it).
set -euo pipefail
R=${1:?usage: 46-timebase.sh ROOT}; H=$(cd "$(dirname "$0")" && pwd)
[[ ${DEVICE:-starlte} == frankel ]] || { echo "46-timebase: not for ${DEVICE:-starlte}"; exit 0; }
HZ=${TIMEBASE_HZ:-38400000}; PY=${PY:-python3}
C=$R/System/Library/Caches/com.apple.dyld; SPEED=${IOS27_TOOLS:-$H/../..}/speed
[[ $HZ =~ ^[1-9][0-9]{6,8}$ ]] || { echo "46-timebase: TIMEBASE_HZ=$HZ is no frequency of a counter" >&2; exit 1; }
[[ $HZ != 24000000 ]] || { echo "46-timebase: 24 MHz: the stock cache is right"; exit 0; }
read -r N D < <("$PY" -I -c 'import sys,math; h=int(sys.argv[1]); g=math.gcd(10**9, h); print(10**9 // g, h // g)' "$HZ")
"$PY" -I "$SPEED/swift-timebase.py" "$C" --numer "$N" --denom "$D" | sed 's/^/46-timebase: swift: /' | tail -2
"$PY" -I "$SPEED/audio-timebase.py" "$C" --numer "$N" --denom "$D" | sed 's/^/46-timebase: audio: /' | tail -2
mkdir -p "$R/private/var/local"; echo "$HZ" > "$R/private/var/local/timebase-hz"
echo "46-timebase: $HZ Hz, $N/$D ns a tick"
