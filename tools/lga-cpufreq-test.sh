#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's CPU speeds (drivers/power/cpufreq/lga, with the Galaxy S9's law in drivers/power/cpufreq/hakios.scion_gov.c) on this
# machine, under the address and undefined-behaviour sanitizers: tools/lga_cpufreq_test.c runs the plain C (which table is
# believed, the ceiling at a temperature) and tools/lga_cpufreq_driver_test.c the driver as it stands on a made-up phone that heats.
# Then the same with one mistake in each copy: every one has to fail, or the tests would not have caught that mistake.
# usage: tools/lga-cpufreq-test.sh [quick]            quick: without the mistakes
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# the kernel's headers the driver names: all of them tools/lga_cpufreq_kernel.h
for h in kern/clock.h kern/startup.h kern/thread.h kern/thread_call.h libkern/libkern.h mach/mach_types.h machine/machine_routines.h pexpert/pexpert.h pexpert/device_tree.h \
    sys/hakios.battery_shown.h sys/hakios.log.h sys/hakios.xnu.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_cpufreq_kernel.h"' > "$tmp/kernel/$h"
done
mkdir "$tmp/right"
cp drivers/power/cpufreq/lga/*.[ch] drivers/power/cpufreq/hakios.scion_gov.[ch] drivers/core/hakios.xnu_cores.h drivers/input/touch/hakios.poll_thread.h "$tmp/right/"
: > "$tmp/right/hakios.core_mhz.h"      # this processor's own instructions: the stand-in's function
# its two register accesses, in one line each, become the made-up phone's
python3 - "$tmp/right/hakios.lga_cpufreq.c" <<'PY'
import sys
text = open(sys.argv[1]).read()
for was, now in (("return *(volatile uint32_t *)(regs + off);", "return test_rd(off);"),
                 ("*(volatile uint32_t *)(regs + SPEED_DOMAIN(c)) = level;", "test_wr(SPEED_DOMAIN(c), level);")):
    if text.count(was) != 1:
        sys.exit("lga-cpufreq-test: a register access is not there exactly once: " + was)
    text = text.replace(was, now)
if "volatile" in text:
    sys.exit("lga-cpufreq-test: a register access this test does not know")
open(sys.argv[1], "w").write(text)
PY
flags="-O1 -g -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all"
plain() {       # plain <directory of the files> <more>: the test of its plain C
	cc $flags $2 -I "$1" -I drivers/soc/lga/cpm tools/lga_cpufreq_test.c -o "$1/plain"
}
driver() {      # driver <directory of the files> <more>: the test that runs its driver
	cc $flags $2 -I "$tmp/kernel" -I "$1" -I drivers/soc/lga/cpm -I drivers/soc/lga/board -I drivers/power/thermal -I drivers/power/thermal/lga -I tools \
	    tools/lga_cpufreq_driver_test.c "$1/hakios.lga_cpufreq.c" "$1/hakios.scion_gov.c" -o "$1/driver"
}
plain "$tmp/right"
driver "$tmp/right"
"$tmp/right/plain"
"$tmp/right/driver"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/right" "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-cpufreq-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	quiet="-Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function"
	plain "$tmp/m$n" "$quiet"
	if timeout 120 "$tmp/m$n/plain" >/dev/null 2>&1; then       # not seen by the rules' test: then the driver's has to
		driver "$tmp/m$n" "$quiet"
		if timeout 120 "$tmp/m$n/driver" >/dev/null 2>&1; then
			echo "lga-cpufreq-test: NOT CAUGHT: $4" >&2
			exit 1
		fi
	fi
	echo "lga-cpufreq-test: caught: $4"
	rm -rf "$tmp/m$n"
}
T=hakios.lga_speed_table.h
C=hakios.lga_speed_ceiling.h
D=hakios.lga_cpufreq.c
mistake $T "{ \"cpu1g0\", 2, 3, 499000, 1200000, 1785000, 3052000 }" "{ \"cpu1g0\", 2, 3, 499000, 1200000, 3052000, 3052000 }" "a soft limit that is not the device tree's"
mistake $T "422000, 1200000, 1632000, 2246000" "422000, 1200000, 1632000, 2438000" "the little cores over Android's own limit"
mistake $T "core >= lga_speed_cluster[c].first + lga_speed_cluster[c].cores" "core > lga_speed_cluster[c].first + lga_speed_cluster[c].cores" "a core counted to the wrong cluster"
mistake $T "if (!t->step[i].usable) {" "if (false) {" "a step that is fused off is taken for a usable one"
mistake $T "if (!t->found) {" "if (false) {" "a domain that the CPM does not have"
mistake $T "mhz > LGA_SPEED_MOST_MHZ" "false" "a step no CPU runs at is believed"
mistake $T "if (s->n != 0 && mhz * 1000 >= s->khz[s->n - 1]) {" "if (false) {" "a table out of order is believed"
mistake $T "s->level[s->n++] = (uint8_t)i;" "s->level[s->n] = (uint8_t)s->n; s->n++;" "the place among the usable steps written as the level"
mistake $T "return s->n >= 2 ? NULL" "return true ? NULL" "a table without a step to go to"
mistake $T "while (i + 1 < s->n && s->khz[i] > khz) {" "while (i + 1 < s->n && s->khz[i + 1] > khz) {" "a step over the limit"
mistake $T "while (i > 0 && s->khz[i] < khz) {" "while (i > 1 && s->khz[i - 1] < khz) {" "a floor under the floor"
mistake $T "while (i < s->n && s->level[i] != reg) {" "while (i + 1 < s->n && s->level[i] != reg) {" "a register with no level taken for the slowest"
mistake $C "#define LGA_SPEED_HOT_MC        80000" "#define LGA_SPEED_HOT_MC        95000" "the floor only when it is far too hot"
mistake $C "#define LGA_SPEED_OLD_MS        500" "#define LGA_SPEED_OLD_MS        50000" "a reading of a minute ago believed"
mistake $C "h->known && h->reads != c->reads" "h->known" "every look taken for a new reading"
mistake $C "c->old_ms = LGA_SPEED_OLD_MS;   /*" "c->old_ms = 0;   /*" "the first reading trusted, however old"
mistake $C "h->pressure >= 2 ||" "h->pressure >= 3 ||" "pressure 2 is not the floor"
mistake $C "h->max_mc < LGA_SPEED_COLDEST_MC ||" "" "no zone read taken for a cool chip"
mistake $C "c->may_rise = fresh && c->hold_ms == 0" "c->may_rise = c->hold_ms == 0" "a rise without a new reading"
mistake $C "c->may_rise = fresh && c->hold_ms == 0" "c->may_rise = fresh" "a rise straight after the CPM lowered a clock"
mistake $C "return (why == LGA_SPEED_BLIND || why == LGA_SPEED_PRESSED)" "return (why == LGA_SPEED_PRESSED)" "full speed without a temperature"
mistake $C "return (why == LGA_SPEED_BLIND || why == LGA_SPEED_PRESSED)" "return (why == LGA_SPEED_BLIND)" "pressure 1 not heard"
mistake $C "(uint32_t)(LGA_SPEED_HOT_MC - max_mc)" "(uint32_t)(max_mc - LGA_SPEED_WARM_MC)" "the hotter, the faster"
mistake $C "if (to >= c->place[cluster]) {" "if (to != c->place[cluster]) {" "up to the ceiling in one go"
mistake $C "		c->place[cluster]--;" "		(void)cluster;" "a ceiling that never rises"
mistake $C "	if (place > c->place[cluster]) {" "	if (false) {" "what the CPM lowered is written over"
mistake $D "if (is > cluster[c].place) {" "if (false) {" "nobody notices that the CPM lowered one"
mistake $D "return cluster[c].kept_not < KEPT_NOT;" "return true;" "writing for ever to a register that does not take it"
mistake $D "if (is == s->n) {" "if (false) {" "going on from a register that holds no level"
mistake $D "	return want == is || ask(c, want);" "	return ask(c, want);" "a write in every window"
mistake $D "want = cluster[c].found > top ? cluster[c].found : top;" "want = top;" "step 2 makes a cluster faster than it was found"
mistake $D "				leave();" "				step = 1;" "the others left at full speed when it stops"
mistake $D "< safe) {" "> safe) {" "... or the slow ones made faster"
mistake $D "if (!look() && step >= 2) {" "if (!look() && step >= 5) {" "going on without the tables"
mistake $D "good = good && cluster[c].found != s->n;" "" "going on from a register that never held a level"
mistake $D "step >= 3 ? cl->normal_khz : cl->safe_khz" "cl->normal_khz" "step 2 over the safe speed"
mistake $D "step >= 4 && battery.why == LGA_SPEED_ENOUGH ? cl->most_khz" "step >= 3 ? cl->most_khz" "step 3 over the stock device tree's limits"
mistake $D "most_mhz != 0 && most_mhz * 1000 < limit" "most_mhz != 0" "lga_cpufreq_max lifts a limit"
mistake $D "limit > cl->floor_khz ? limit : cl->floor_khz" "limit" "a limit under the floor"
mistake $D "busy > cluster[c].load ? busy : cluster[c].load" "busy" "the last core's load for the busiest one's"
mistake $D "&& idle_before[i] != 0" "" "a core that never started taken for a busy one"
mistake $D "    s->khz[top], WINDOW_MS));" "    cluster[c].limit, WINDOW_MS));" "the load goes over the ceiling"
mistake $D "if (!lga_board_is_phone()) {" "if (false) {" "the registers mapped where there is no Pixel"
mistake $D "|| cpm < 3) {" "|| cpm < 1) {" "started without the mailbox"
mistake $D "#define PRIORITY                92" "#define PRIORITY                31" "a full load keeps it from slowing down"
mistake $D "say_now(&heat, heat.pressure == 0);" "say_now(&heat, true);" "a resting core is waited for"
mistake $D "#define SPEED_DOMAIN(d)         (0x790 + 8 * (d))" "#define SPEED_DOMAIN(d)         (0x790 + 4 * (d))" "the registers four bytes apart"
B=hakios.lga_speed_battery.h
mistake $D "step >= 4 && battery.why == LGA_SPEED_ENOUGH ? cl->most_khz" "step >= 4 ? cl->most_khz" "full speed whatever the battery"
mistake $D "if (step >= 4 && battery_ms >= BATTERY_MS) {" "if (step >= 4 && battery.why != LGA_SPEED_ENOUGH && battery_ms >= BATTERY_MS) {" "the gauge not asked again once it was good"
mistake $D "			battery_ms = 0;
			look_at_battery" "			look_at_battery" "the gauge asked in every window: the minute is over in three seconds"
mistake $D "shown.percent, shown.mv, shown.ma," "shown.percent, shown.mv, -shown.ma," "charging taken for drawing"
mistake $B "if (!is->known) {" "if (false) {" "the numbers of a gauge that does not answer"
mistake $B "has ? LGA_SPEED_KEEP_PERCENT : LGA_SPEED_GET_PERCENT" "LGA_SPEED_KEEP_PERCENT" "full speed given at 40%"
mistake $B "has ? LGA_SPEED_KEEP_MV : LGA_SPEED_GET_MV" "LGA_SPEED_KEEP_MV" "full speed given at 3.6 V"
mistake $B "has ? LGA_SPEED_KEEP_CENTI : LGA_SPEED_GET_CENTI" "LGA_SPEED_GET_CENTI" "lost between 5 and 10 C"
mistake $B "is->ma <= -LGA_SPEED_DRAWN_MA" "is->ma >= LGA_SPEED_DRAWN_MA" "the current's sign the wrong way round"
mistake $B "	b->good_ms = 0;" "" "a bad second does not start the minute again"
mistake $B "b->good_ms >= LGA_SPEED_GOOD_MS ? LGA_SPEED_ENOUGH : LGA_SPEED_NOT_YET" "LGA_SPEED_ENOUGH" "given back at once"
echo "lga-cpufreq-test: all $n mistakes were caught"
