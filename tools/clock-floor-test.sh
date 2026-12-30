#!/bin/sh
# SPDX-License-Identifier: MIT-0
# clock-floor-test.sh : the calendar floor's rules (tools/ios27/clock/clock_floor.h) on the host, the daemon compiled for the
# host with every warning an error, and the rules' test shown to catch four faults put into the header on purpose.
set -eu
H=$(cd "$(dirname "$0")" && pwd); S=$H/ios27/clock
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}
$CC -std=c11 -Wall -Wextra -Werror -I"$S" -o "$T/t" "$S/clock_floor_test.c"
"$T/t"
$CC -std=c11 -D_DARWIN_C_SOURCE -D_DEFAULT_SOURCE -Wall -Wextra -Werror -fsyntax-only -I"$S" "$S/scion-clockd.c"
n=0
fault() {       # fault NAME SED-EXPRESSION : the test must fail on the header with this change
	mkdir -p "$T/m"; sed "$2" "$S/clock_floor.h" > "$T/m/clock_floor.h"
	cmp -s "$S/clock_floor.h" "$T/m/clock_floor.h" && { echo "clock-floor-test: fault '$1' changed nothing"; exit 1; }
	cp "$S/clock_floor_test.c" "$T/m/"     # beside the changed header: "clock_floor.h" is looked for there first
	$CC -std=c11 -o "$T/tm" "$T/m/clock_floor_test.c" 2>/dev/null
	if timeout 60 "$T/tm" >/dev/null 2>&1; then echo "clock-floor-test: fault '$1' was NOT caught"; exit 1; fi
	n=$((n + 1))
}
fault "lowers the clock" 's/floor > 0 \&\& now < floor ? floor : 0/floor > 0 ? floor : 0/'
fault "believes any saved time" 's/saved > build \&\& saved - build <= CLOCK_FLOOR_MAX_AHEAD/saved > build/'
fault "believes a save before the build" 's/saved > build \&\& saved - build/saved > 0 \&\& saved - build/'
fault "the file goes back" 's/build > 0 \&\& now > saved \&\& now >= build/build > 0 \&\& now >= build/'
# the daemon itself, with made-up files and a made-up clock (CLOCK_FLOOR_TEST: nothing is set, the line is printed)
$CC -std=c11 -D_DARWIN_C_SOURCE -D_DEFAULT_SOURCE -DCLOCK_FLOOR_TEST -Wall -Wextra -Werror -I"$S" -o "$T/d" "$S/scion-clockd.c"
B=1797782400; BOOT=1796936910      # a root built 20 Dec 2026 16:00 UTC; the BOOT image's sweetepoch= of 10 Dec
run() { "$T/d" "$T/build" "$T/last" "$1" 2>&1; }      # the line goes to stderr (and to the console, if it opens)
want() {        # want NAME LINE-PATTERN SAVED-AFTER : the line said and what the save file then holds ("" = no file)
	case "$out" in *"$2"*) ;; *) echo "clock-floor-test: $1: said '$out'"; exit 1 ;; esac
	got=$(cat "$T/last" 2>/dev/null || true)
	[ "$got" = "$3" ] || { echo "clock-floor-test: $1: the save file holds '$got', want '$3'"; exit 1; }
}
echo $B > "$T/build"; rm -f "$T/last"
out=$(run $BOOT);               want "first boot of a root" "said 2026-12-10 21:08:30 UTC; raised to 2026-12-20 16:00:00 UTC (when this root was built)" "$B"
echo $((B + 3600)) > "$T/last"
out=$(run $BOOT);               want "a restart" "raised to 2026-12-20 17:00:00 UTC (the last time saved on this phone)" "$((B + 3600))"
out=$(run $((B + 7200)));       want "the clock already ahead" "not behind the floor 2026-12-20 17:00:00 UTC: left alone" "$((B + 7200))"
out=$(run $((B + 7000)));       want "a clock behind the save again: raised, the file as it was" "raised to 2026-12-20 18:00:00 UTC (the last time saved on this phone)" "$((B + 7200))"
echo $((B + 20 * 366 * 86400)) > "$T/last"
out=$(run $BOOT);               want "a saved time twenty years on is not believed" "raised to 2026-12-20 16:00:00 UTC (when this root was built)" "$((B + 20 * 366 * 86400))"
echo garbage > "$T/last"
out=$(run $BOOT);               want "a save file that is not a number is written over" "raised to 2026-12-20 16:00:00 UTC (when this root was built)" "$B"
out=$(run $((B + 60)));         want "a minute on" "not behind the floor 2026-12-20 16:00:00 UTC: left alone" "$((B + 60))"
rm -f "$T/build" "$T/last"
out=$(run $BOOT);               want "no stamp and nothing compiled in" "not behind the floor (none known): left alone" ""
echo "clock-floor-test: passed; $n faults put in on purpose were caught; the daemon's line and save file in 8 cases"
