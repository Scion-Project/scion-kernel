#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's temperatures (drivers/power/thermal/lga) on this machine, under the address and undefined-behaviour sanitizers:
# tools/lga_thermal_test.c runs the plain C (which reading is believed, the level, the shutdown, a thermistor's degrees, the
# surface's, the cores left idle) and tools/lga_thermal_driver_test.c the driver as it stands, with the shared provider, on a made-up phone. Then the
# same with one mistake in each copy: every one has to fail, or the tests would not have caught that mistake.
# usage: tools/lga-thermal-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# the kernel's headers those files name: all of them tools/lga_thermal_kernel.h
for h in IOKit/IOPlatformExpert.h kern/clock.h kern/processor.h kern/startup.h kern/thread.h kern/thread_call.h libkern/libkern.h \
    mach/mach_types.h mach/processor.h mach/processor_info.h \
    machine/machine_routines.h pexpert/pexpert.h sys/errno.h sys/hakios.input.h sys/hakios.log.h sys/hakios.xnu.h sys/reboot.h \
    sys/sysctl.h sys/systm.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_thermal_kernel.h"' > "$tmp/kernel/$h"
done
echo '#include_next <sys/errno.h>' >> "$tmp/kernel/sys/errno.h"
echo 'int hakios_battery_temperature(void);' >> "$tmp/kernel/sys/hakios.input.h"
mkdir "$tmp/right"
cp drivers/power/thermal/lga/*.[ch] drivers/power/thermal/hakios.thermal_provider.[ch] drivers/power/thermal/hakios.thermal_ladder.h \
    drivers/power/thermal/hakios.thermal_reading.h drivers/power/thermal/hakios.thermal_say.h drivers/core/hakios.xnu_cores.h "$tmp/right/"
plain() {       # plain <directory of the files> <more>: the test of its plain C
	cc -O1 -g -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-parameter $2 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I drivers/soc/lga/cpm \
	    tools/lga_thermal_test.c -lm -o "$1/plain"
}
driver() {      # driver <directory of the files> <more>: the test that runs its driver
	cc -O1 -g -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-parameter $2 -fsanitize=address,undefined -fno-sanitize-recover=all -I "$tmp/kernel" -I "$1" \
	    -I drivers/soc/lga/cpm -I tools tools/lga_thermal_driver_test.c "$1/hakios.lga_thermal.c" "$1/hakios.lga_thermal_act.c" "$1/hakios.lga_thermal_watch.c" \
	    "$1/hakios.thermal_provider.c" -o "$1/driver"
}
plain "$tmp/right"
driver "$tmp/right"
"$tmp/right/plain"
"$tmp/right/driver"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/right" "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-thermal-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	quiet="-Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function"
	plain "$tmp/m$n" "$quiet"
	if timeout 120 "$tmp/m$n/plain" >/dev/null 2>&1; then       # not seen by the rules' test: then the driver's has to
		driver "$tmp/m$n" "$quiet"
		if timeout 120 "$tmp/m$n/driver" >/dev/null 2>&1; then
			echo "lga-thermal-test: NOT CAUGHT: $4" >&2
			exit 1
		fi
	fi
	echo "lga-thermal-test: caught: $4"
	rm -rf "$tmp/m$n"
}
B=hakios.thermal_reading.h
L=hakios.thermal_ladder.h
R=hakios.lga_thermal_rules.h
D=hakios.lga_thermal.c
A=hakios.lga_thermal_act.c
C=hakios.lga_thermal_cores.h
N=hakios.lga_ntc.h
S=hakios.lga_skin.h
P=hakios.thermal_provider.c
W=hakios.lga_thermal_watch.c
mistake $B 'mc >= range->min_mc &&' '' 'a zero believed: a dead sensor reads as cool'
mistake $B '&& mc <= range->max_mc;' ';' 'any number believed'
mistake $B 'ok = d <= allow && -d <= allow;' 'ok = d <= allow;' 'a fall of any size believed'
mistake $B '* ((int64_t)r->missed + 1);' ';' 'a real jump never believed'
mistake $L 'if (want > l->level) {' 'if (want > l->level + 1) {' 'the first level never entered'
mistake $L 'l->since > hold' 'true' 'a level given up as soon as it is cooler'
mistake $L '++l->below >= dwell' '++l->below >= 1' 'one cool reading is enough'
mistake $L 'l->level--;' 'l->level = stay;' 'all levels down at once'
mistake $L 't >= trip[k] - less' 't > trip[k] - less' 'a point reached is not over it'
mistake $R 'z->trip_c[2] * 1000, z->trip_c[3] * 1000,' 'z->trip_c[3] * 1000, z->trip_c[4] * 1000,' 'the points a step up from stock'
mistake $R 'z->trip_c[7] * 1000,' '125000,' 'the shutdown over the stock limit'
mistake $R '{ 0, 65000, 70000, 75000 }, 80000,' '{ 0, 65000, 70000, 75000 }, 85000,' "stock's critical point taken for its hot one"
mistake $R '#define LGA_THERMAL_NTC_SOC     7' '#define LGA_THERMAL_NTC_SOC     6' 'another thermistor'
mistake $R 'bool expected = t->s[i].reading.seen || i < LGA_THERMAL_CORE_ZONES;' 'bool expected = true;' 'a block that is not there taken for a failure'
mistake $R 'bool expected = t->s[i].reading.seen || i < LGA_THERMAL_CORE_ZONES;' 'bool expected = t->s[i].reading.seen;' 'a kernel that never sees a temperature calls it cool'
mistake $R '&& sensor.trip_mc[1] != 0 &&' '&&' 'a thermistor that is only shown holds the level up'
mistake $R '			want = want > LGA_THERMAL_LOST_LEVEL ? want : LGA_THERMAL_LOST_LEVEL;' '' 'a lost sensor changes nothing'
mistake $R 't->s[i].stay = t->s[i].stay > LGA_THERMAL_LOST_LEVEL ? t->s[i].stay : LGA_THERMAL_LOST_LEVEL;' 't->s[i].stay = LGA_THERMAL_LOST_LEVEL;' 'a hot sensor that fails lets the level fall'
mistake $R 'mc[i] == LGA_THERMAL_OFF_MC && i >= LGA_THERMAL_CORE_ZONES' 'mc[i] == LGA_THERMAL_OFF_MC' "a core's zone believed off"
mistake $R '			t->s[i].stay = t->s[i].at_stop = t->s[i].at_cut = 0;' '' 'a block switched off stays hot'
mistake $R '#define LGA_THERMAL_STOP_AFTER  3' '#define LGA_THERMAL_STOP_AFTER  1' 'one reading shuts the phone down'
mistake $R 'mc[i] >= stop ? t->s[i].at_stop + 1 : 0' 'mc[i] >= stop ? t->s[i].at_stop + 1 : t->s[i].at_stop' 'readings at the limit counted over a whole day'
mistake $R 'stop_mc != 0 && stop_mc < sensor->stop_mc ? stop_mc :' 'stop_mc != 0 ? stop_mc :' 'the limit raised from the command line'
mistake $R 'return stop_mc != 0 && stop_mc <' 'return 0 && stop_mc <' 'the shutdown cannot be tried on a cool phone'
mistake $R 'if (lga_thermal_sure(t, i, lga_thermal_stop_at(&sensor, stop_mc))) {' 'if (1) {' 'one broken sensor shuts the phone down'
mistake $R '#define LGA_THERMAL_CUT_MC      120000' '#define LGA_THERMAL_CUT_MC      130000' 'the cut-off far over the stock limit'
mistake $R '#define LGA_THERMAL_CUT_AFTER   2' '#define LGA_THERMAL_CUT_AFTER   1' 'one reading cuts the phone off'
mistake $R '#define LGA_THERMAL_CUT_WARM_MC 60000' '#define LGA_THERMAL_CUT_WARM_MC 45000' 'a broken sensor in a warm phone cuts it off'
mistake $R 'cut_mc != 0 && cut_mc < LGA_THERMAL_CUT_MC ? cut_mc' 'cut_mc != 0 ? cut_mc' 'the cut-off raised'
mistake $R 'i < CPM_THERMAL_ZONES && mc[i] >= cut ?' 'mc[i] >= cut ?' 'the slow board cuts the phone off'
mistake $R '{ 1000, 150000, 25000 }' '{ 1000, 119000, 25000 }' 'the hottest readings not believed'
mistake $R '	return !any;' '	return false;' 'the last sensor that reads not believed'
mistake $R 'i != but &&' '' 'a sensor agreeing with itself'
mistake $R '&& t->s[i].reading.missed == 0) {
			if (' ') {
			if (' 'a shutdown on a reading of a while ago'
mistake $R 'if (i < CPM_THERMAL_ZONES && r->seen &&' 'if (r->seen &&' 'the battery named as the hottest of the chip'
mistake $R '		if (mc[i] != LGA_THERMAL_NOT_ASKED_MC &&' '		if (' 'a sensor whose turn it is not taken for a silent one'
mistake $R 'bool fast = t->ladder.level != 0;' 'bool fast = false;' 'a level held for longer than its seconds'
mistake $R '#define LGA_THERMAL_FAST_MS     100' '#define LGA_THERMAL_FAST_MS     1000' 'one reading a second: 32 degrees further at full load'
mistake $R '#define LGA_THERMAL_FAST_MC     60000' '#define LGA_THERMAL_FAST_MC     110000' 'asked faster only when it is too late'
mistake $R '#define LGA_THERMAL_FAST_ZONES  5 ' '#define LGA_THERMAL_FAST_ZONES  1 ' 'one zone watched, another heats'
mistake $R '(r->missed != 0 && lga_thermal_expected(t, i))' 'false' 'a silent zone asked again at leisure'
mistake $R 'v.cause = t->ladder.level != 0 ? v.cause : LGA_THERMAL_NOBODY;' '' 'a sensor blamed for nothing'
mistake $N '55584, 53087,' '53087, 53087,' 'a point of the table wrong'
mistake $N '#define LGA_NTC_FIRST_C         (-25)' '#define LGA_NTC_FIRST_C         (-20)' 'five degrees off'
mistake $N '	return THERMAL_NOT_READ_MC;' '	return LGA_NTC_FIRST_C * 1000;' 'a thermistor that hangs loose reads as cold'
mistake $R '{ 0, 46000, 48000, 55000 }, 60000,' '{ 0, 46000, 48000, 55000 }, 0,' 'no limit to a hot battery'
mistake $R '{ 0, 43000, 45000, 52000 }, 55000,' '{ 0, 43000, 45000, 52000 }, 65000,' 'the surface shut down at ten degrees over stock'
mistake $R 'LGA_THERMAL_LEVELS, mc[i], sensor.hyst_mc)' 'LGA_THERMAL_LEVELS, mc[i], LGA_THERMAL_HYST_MC)' "the skin's level left as late as a core's"
mistake $S 'coldest != THERMAL_NOT_READ_MC || most >= hot_mc ? most' 'true ? most' 'a surface that is missing a thermistor reads as cool'
mistake $S 'coldest != THERMAL_NOT_READ_MC || most >= hot_mc ? most' 'coldest != THERMAL_NOT_READ_MC ? most' 'one missing thermistor hides a hot phone'
mistake $S 'if (second == THERMAL_NOT_READ_MC) {' 'if (0) {' 'two missing thermistors, and still a number'
mistake $S '(ntc_mc[i] > least ? ntc_mc[i] : least)' 'ntc_mc[i]' 'a thermistor stuck in the frost hides a hot phone'
mistake $S 'sure[i] = ntc_mc[i] < second + LGA_SKIN_APART_MC ?' 'sure[i] = true ?' 'one thermistor stuck hot shuts the phone down'
mistake $S '#define LGA_SKIN_APART_MC       10000' '#define LGA_SKIN_APART_MC       30000' 'one thermistor trusted too far from the others'
mistake $S 'LGA_SKIN_THERMISTORS - 1; i++' 'LGA_SKIN_THERMISTORS; i++' 'the thermistor beside the chip a witness for one that is broken'
mistake $R 'if (lga_skin_sure_mc(ntc_mc) < stop_mc) {' 'if (0) {' "the surface's shutdown on one thermistor's word"
mistake $R 'if (i == LGA_THERMAL_SOC && ' 'if (0 && ' "soc_therm believed over a chip that is far cooler"
mistake $R 'i == LGA_THERMAL_SKIN && n < LGA_THERMAL_BATTERY' 'false' 'a thermistor broken from the start: the surface unwatched, and nobody told'
mistake $D 'lga_skin_whole(&mc[CPM_THERMAL_ZONES]) ?' 'true ?' 'a surface without all its thermistors, not said'
mistake $W 'i >= CPM_THERMAL_ZONES && i != LGA_THERMAL_SKIN' 'i >= CPM_THERMAL_ZONES' 'the surface not in the line a second'
mistake $S 'mc > most ?' 's == 0 ?' 'the first sum and not the largest'
mistake $S '{   4,  42,  53, 153, 533, 106,  17,  91 }, 350' '{   4,  42,  53, 153, 333, 106,  17,  91 }, 350' 'a share wrong'
mistake $D 'lga_skin_mc(&mc[CPM_THERMAL_ZONES],' 'lga_skin_mc(&mc[0],' "the surface made of the chip's zones"
mistake $C 'level >= 3 ? 6 : level == 2 ? 3 : level' 'level >= 3 ? 3 : level == 2 ? 6 : level' 'more cores left idle when it is cooler'
mistake $C 'c[i].cpu != boot_cpu &&' '' 'the core the kernel started on left idle'
mistake $C 'rest < n - 2 ? rest : n - 2' 'rest' 'fewer than two cores left'
mistake $C 'c[i].core > largest->core' 'c[i].cpu > largest->cpu' "the kernel's numbers taken for the chip's"
mistake $C 'mpidr >> 8 & 0xff : mpidr & 0xff' 'mpidr & 0xff : mpidr & 0xff' 'every core taken for core 0'
mistake $D 'step == 0) {' 'false) {' 'started without being asked'
mistake $D 'if (step > STEP_MOST) {' 'if (0) {' 'a step there is not'
mistake $D 'cpm < 3) {' 'cpm < 2) {' 'started without the CPM'
mistake $D 'if (step >= 3) {' 'if (step >= 2) {' 'the CPM told something at the step that only asks'
mistake $D 'step >= 4 && z <' 'step >= 3 && z <' 'the governor set up a step early'
mistake $D 'if (step < 2) {' 'if (0) {' 'one look that never ends'
mistake $D 'off ? LGA_THERMAL_OFF_MC : THERMAL_NOT_READ_MC' '0' "a refusal, or a block that is off, taken for zero degrees"
mistake $D 'the chip: %.*s\n", (int)now_board - 1, now_sensors' 'the chip: %s\n", now_sensors' 'a line longer than the log shows'
mistake $D 'if (why != why_not[i] &&' 'if (' 'the same line every second'
mistake $D 'if (!off_said[i]) {' 'if (1) {' 'a line each time the GPU rests'
mistake $D 'since_all = pause + (all ? 0 : since_all);' 'since_all = pause;' 'the board and the battery asked once and never again'
mistake $D 'if (now || (said && all)) {' 'if (said) {' 'the minute for iOS to shut down over in six seconds'
mistake $D 'if (rest_cores != 0) {' 'if (1) {' 'lga_thermal_park= not read'
mistake $D '	limit(&v, all);' '(void)limit;' 'too hot, and nothing done'
mistake $D 'if (now || (said && all)) {' 'if (now) {' 'a shutdown begun and forgotten'
mistake $D 'state.s[v->hottest].reading.last_mc : HAKIOS_THERMAL_NOT_READ_MC;' 'state.s[v->hottest].reading.last_mc : now_max_mc;' 'the last temperature for ever'
mistake $D 'now_pressure = (int)state.ladder.level;' 'now_pressure = (int)v->changed;' 'iOS told something else'
mistake $D 'step >= 2 && hakios_thermal_register' 'hakios_thermal_register' 'one look published as if it went on'
mistake $A 'if (mask != given) {' 'if (1) {' 'the scheduler told every second'
mistake $A 'if (calls == 0 && kernel_thread_start' 'if (kernel_thread_start' 'a shutdown started every second'
mistake $A 'if (++calls > HARD_AFTER) {' 'if (0) {' 'a shutdown that hangs keeps the phone hot'
mistake $A '#define HARD_AFTER              60' '#define HARD_AFTER              3' 'switched off while iOS still writes'
mistake $A 'if (PE_halt_restart == NULL) {' 'if (0) {' 'a system shut down that then cannot switch off'
mistake $P 'provider->pressure != NULL;' 'true;' 'a pressure from a driver that has none'
mistake $A '		(void)PE_halt_restart(kPERestartCPU);' '		;' 'a power-off that is refused, and nothing else tried'
mistake $D 'celsius < least || celsius > most' 'celsius < least' 'a limit over the highest taken'
mistake $D 'v->cut != LGA_THERMAL_NOBODY && (!cut || all)' 'false' 'far too hot, and nothing done'
mistake $D 'if (watch != 0) {' 'if (1) {' 'a line a second that nobody asked for'
mistake $W 'r->last_mc > peak[i])' 'false)' 'the first reading of a second for its highest'
mistake $W '		seen[i] = false;' '' 'the highest of all time'
mistake $W '|| !basic.running ||' '||' 'a core that is not there shown as busy'
mistake $W 'runs && ran[i]' 'runs' 'a share of a time nobody counted'
mistake $W '		before[i] = ticks;' '' 'the idle time since the start taken for a second'
mistake hakios.lga_thermal_watch.h 'return share < 100 ? (uint32_t)share : 100;' 'return (uint32_t)share;' 'more idle than there was time'
echo "lga-thermal-test: all $n mistakes caught"
