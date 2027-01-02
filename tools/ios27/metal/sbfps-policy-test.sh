#!/bin/sh
# tools/ios27/metal/sbfps-policy-test.sh: sbfps's rules (tools/ios27/metal/sbfps_policy.h) on the host.
#   1. a request under 60 is raised to 60 (most and preferred); one that allows 60 keeps its range; 0 stays "not said";
#   2. a display link is raised only while in use (a touch less than SBFPS_HOLD_MS ago), else gets what was asked;
#   3. the Clock icon's link (a clock-only link) is never raised, and while idle gets at most SBFPS_IDLE_FPS, its range
#      still a range (minimum <= preferred <= maximum);
#   4. the touch rule: no touch ever, a touch in the future (a clock moved back), the hold's edge.
# The twins: the same checks on copies with one rule broken (always raised; idle cap missing; clock raised while in use;
# the hold never ending; the hold's edge one off); each must fail, else the checks check nothing.
# Linux or macOS; needs a C compiler and sed.   sh tools/ios27/metal/sbfps-policy-test.sh
set -u
M=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/sbfps-policy.XXXXXX"); trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}

cat > "$T/t.c" <<'C'
#include <stdio.h>
#include "sbfps_policy.h"
static int bad, n;
static void want(const char *what, sbfps_range got, float lo, float hi, float pref)
{
	n++;
	if (got.minimum != lo || got.maximum != hi || got.preferred != pref) {
		printf("FAIL %s: got %.0f..%.0f/%.0f, want %.0f..%.0f/%.0f\n", what, got.minimum, got.maximum, got.preferred, lo, hi, pref);
		bad++;
	}
}
static void truth(const char *what, int got, int wanted)
{
	n++;
	if (!got != !wanted) {
		printf("FAIL %s: got %d, want %d\n", what, got, wanted);
		bad++;
	}
}
int main(void)
{
	sbfps_range home = { 15, 120, 15 }, low = { 0, 30, 30 }, fine = { 30, 120, 60 }, none = { 0, 0, 0 }, fps60 = { 0, 60, 60 };
	sbfps_range clock = { 15, 120, 15 }, r;

	want("raise 15..120/15", sbfps_raise(home), 15, 120, 60);
	want("raise 0..30/30", sbfps_raise(low), 0, 60, 60);
	want("raise keeps 30..120/60", sbfps_raise(fine), 30, 120, 60);
	want("raise keeps not-said", sbfps_raise(none), 0, 0, 0);

	want("in use: home raised", sbfps_link_range(home, 1, 0), 15, 120, 60);
	want("in use: 30 fps link raised", sbfps_link_range(low, 1, 0), 0, 60, 60);
	want("idle: home as asked", sbfps_link_range(home, 0, 0), 15, 120, 15);
	want("idle: 30 fps link as asked", sbfps_link_range(low, 0, 0), 0, 30, 30);

	want("in use: clock as asked", sbfps_link_range(clock, 1, 1), 15, 120, 15);
	r = sbfps_link_range(clock, 0, 1);
	want("idle: clock capped", r, SBFPS_IDLE_FPS, SBFPS_IDLE_FPS, SBFPS_IDLE_FPS);
	want("idle: clock asking 60 fps capped", sbfps_link_range(fps60, 0, 1), 0, SBFPS_IDLE_FPS, SBFPS_IDLE_FPS);
	want("idle: clock not said capped", sbfps_link_range(none, 0, 1), 0, SBFPS_IDLE_FPS, SBFPS_IDLE_FPS);
	sbfps_range slow = { 1, 2, 1 };
	want("idle: clock already slower kept", sbfps_link_range(slow, 0, 1), 1, 2, 1);
	truth("idle cap stays a range", r.minimum <= r.preferred && r.preferred <= r.maximum, 1);

	truth("never touched: not in use", sbfps_in_use(100000, 0, 0), 0);
	truth("never touched, 1 s after the start: not in use", sbfps_in_use(1000, 0, 0), 0);
	truth("touched just now: in use", sbfps_in_use(100000, 100000, 1), 1);
	truth("touched hold-1 ms ago: in use", sbfps_in_use(100000, 100000 - (SBFPS_HOLD_MS - 1), 1), 1);
	truth("touched hold ms ago: idle", sbfps_in_use(100000, 100000 - SBFPS_HOLD_MS, 1), 0);
	truth("touch stamped in the future: idle", sbfps_in_use(100000, 200000, 1), 0);
	truth("changed: same", sbfps_changed(home, home), 0);
	truth("changed: other", sbfps_changed(home, fine), 1);

	printf("%s: %d checks, %d failed\n", bad ? "FAIL" : "PASS", n, bad);
	return bad != 0;
}
C

run() {   # run NAME HEADER-DIR: build and run the checks against that header; 0 when all pass
	$CC -std=c99 -Wall -Werror -I"$2" -o "$T/t-$1" "$T/t.c" 2> "$T/cc-$1.txt" || { cat "$T/cc-$1.txt"; return 2; }
	"$T/t-$1" > "$T/out-$1.txt"
}
run real "$M" || { cat "$T/out-real.txt"; echo "sbfps-policy-test: FAIL"; exit 1; }
tail -1 "$T/out-real.txt"

twin() {   # twin NAME SED: a broken copy of the header must fail the checks
	mkdir -p "$T/$1"; sed "$2" "$M/sbfps_policy.h" > "$T/$1/sbfps_policy.h"
	cmp -s "$M/sbfps_policy.h" "$T/$1/sbfps_policy.h" && { echo "twin $1: the edit did not apply"; exit 1; }
	if run "$1" "$T/$1"; then echo "twin $1: PASSED (the checks miss it)"; exit 1; fi
	echo "twin $1: fails, as it must"
}
twin always-raised   's/return in_use ? sbfps_raise(asked) : asked;/return sbfps_raise(asked);/'
twin no-idle-cap     's/return in_use ? asked : sbfps_idle_cap(asked);/return asked;/'
twin clock-raised    's/return in_use ? asked : sbfps_idle_cap(asked);/return in_use ? sbfps_raise(asked) : sbfps_idle_cap(asked);/'
twin hold-forever    's/now_ms - last_touch_ms < SBFPS_HOLD_MS/1/'
twin hold-edge       's/now_ms - last_touch_ms < SBFPS_HOLD_MS/now_ms - last_touch_ms <= SBFPS_HOLD_MS/'
twin never-touched   's/return touched_ever && /return /'
echo "sbfps-policy-test: PASS"
