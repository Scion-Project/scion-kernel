#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's sensor driver (drivers/input/sensors/lga, with the poller, the chips and the software I2C master under it) on this
# machine: the files as they stand, on a made-up phone whose chips see only their two wires, under the address and
# undefined-behaviour sanitizers. Then the same with one mistake in each copy: every one has to fail.
# usage: tools/lga-sensors-test.sh          (SENSORS_LOG=1: also what the driver says in each scenario)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for h in kern/clock.h kern/startup.h kern/thread.h kern/thread_call.h libkern/libkern.h mach/mach_time.h mach/mach_types.h pexpert/pexpert.h \
    sys/hakios.log.h sys/hakios.xnu.h sys/systm.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "lga_sensors_kernel.h"' > "$tmp/kernel/$h"
done
cp userland/src/hakios.sensors.h "$tmp/kernel/sys/hakios.sensors.h"
mkdir "$tmp/right"
cp drivers/input/sensors/*.h drivers/input/sensors/chips/*.h drivers/input/sensors/lga/hakios.* drivers/soc/i2c/hakios.soft_i2c.h "$tmp/right/"
build() {       # build <directory of the files> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers $3 -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -I "$tmp/kernel" -I "$1" -I drivers/soc/lga/cpm -I drivers/soc/lga/gpio -I tools \
	    tools/lga_sensors_test.c "$1/hakios.lga_sensors.c" "$1/hakios.lga_sensor_wires.c" -o "$2"
}
# as with a tree whose HID services say how often iOS wants samples, and as with one whose do not
rates=-DHAKIOS_SENSOR_HID_RATES=1
build "$tmp/right" "$tmp/test"
"$tmp/test"
build "$tmp/right" "$tmp/test" $rates
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/right" "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-sensors-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" "$rates -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function"
	if timeout 120 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lga-sensors-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lga-sensors-test: caught: $4"
	rm -rf "$tmp/m$n"
}
D=hakios.lga_sensors.c
W=hakios.lga_sensor_wires.c
P=hakios.sensor_poll.h
T=hakios.sensor_text.h
mistake $D '!PE_parse_boot_argn("lga_sensors", &mode, sizeof(mode)) ||' 'PE_parse_boot_argn("lga_sensors", &mode, sizeof(mode)) &&' 'started without its argument'
mistake $D '!PE_parse_boot_argn("lga_sensors_power", &may, sizeof(may)) || may != 1' 'false' 'the supplies turned on without leave'
mistake $D 'aoc == 2 || aoc == 3 ?' 'true ?' 'the wires of a core without power'
mistake $D 'aoc == 2 || aoc == 3 ?' 'aoc == 1 ?' 'another state taken for on'
mistake $D '	if (on_1v8 && on_3v3) {' '	if (false) {' 'supplies that are on asked for again'
mistake $D '		delay_for_interval(SUPPLY_SETTLE_MS, NSEC_PER_MSEC);
' '' 'the chips not waited for after their power'
mistake $D 'if (!(chips & 1u << i))' 'if (false)' 'chips touched that were not named'
mistake $D 'why == NULL && mode >= 2' 'why == NULL' 'the look that goes on to measure'
mistake $D '	if (mode < 3) {
		return usual_ms[type];
	}
' '' 'nothing measured for the log'
mistake $D '	if (mode >= 3) {
		hakios_sensor_feed_post(s);' '	if (mode >= 9) {
		hakios_sensor_feed_post(s);' 'nothing handed on'
mistake $D '!(hid_mask & hid_bit[type])' 'false' 'chips that measure what no service takes'
mistake $D 'hakios_sensor_feed_open() &&' 'false &&' 'the rotation without its samples'
mistake $D 'type == HAKIOS_SENSOR_ACCEL ? usual' 'true ? usual' 'everything measured for the rotation'
mistake $D 'if (program == HAKIOS_SENSOR_RATE_BOOT)' 'if (true)' 'what programs ask for not heard'
mistake $D 'program < hid' 'program > hid' 'the longer of two rates taken'
mistake $D '(hid == 0 || program' '(program' 'a program without iOS not heard'
mistake $D 'program != 0 && (' '(' 'a program that turns off what iOS wants'
mistake $D '			hakios_sensors_hid_rates(take_hid_rate);
' '' 'iOS not heard'
mistake $D 'hid_ms[type] != 0 || ' '' 'the light at its own rate whatever iOS asks'
mistake $D '(type != HAKIOS_SENSOR_LIGHT && type != HAKIOS_SENSOR_PROXIMITY)' 'true' 'light and proximity not read before they are asked for'
mistake $D 'asked_ms[type] = HAKIOS_SENSOR_RATE_BOOT;' ';' 'what programs asked for kept after they are gone'
mistake $D 'ms - traced_ms[s->type] >= TRACE_EVERY_MS' 'true' 'every sample in the log'
mistake $D 'imu_axes[3] = { 2, -1, 3 }' 'imu_axes[3] = { 1, 2, 3 }' 'the IMU as the Pixel 10 Pro has it'
mistake $D 'mag_axes[3] = { -2, -1, -3 }' 'mag_axes[3] = { 2, -1, 3 }' 'the magnetometer as the IMU sits'
mistake $D 'unit[i].failed <= FAILURES_SAID || ' 'true || ' 'a dead chip in the log for ever'
mistake $D 'light.with_display = PE' 'light.near = PE' 'the setting of the display not taken'
mistake $D 'START_WAIT_MS           2000' 'START_WAIT_MS           0' 'started before the CPM is there'
mistake $W 'if (lga_pad_function_of(s->function) != LGA_PAD_PLAIN)' 'if (false)' 'the owner of the wires not looked at'
mistake $W '		lost = true;
' '' 'the wires taken back from the AoC'
mistake $W 'lga_pad_function_of(s[0].function) != LGA_PAD_PLAIN || ' '' 'a pad of somebody else'"'"'s opened'
mistake $W '			why = hakios_lga_gpio_input(LGA_GPIO_AOC, w->pad[i]);' '			;' 'the inputs not on'
mistake $W 'w->pad[i], LGA_PAD_PULL_UP' 'w->pad[i], LGA_PAD_PULL_NONE' 'the wires without a pull'
mistake $W 'w->pad[i], w->pull_was[i]' 'w->pad[i], LGA_PAD_PULL_UP' 'the pulls left on'
mistake $W 'w->open && !lost && i < 2' 'i < 2' 'pads closed that were never opened'
mistake $W '.pad = { 67, 68 }' '.pad = { 68, 67 }' 'clock and data the wrong way round'
mistake $P '== 2;' '!= 0;' 'a mirror taken for a turn'
mistake $P 'if (wanted != u->running)' 'if (wanted != 0 && wanted != u->running)' 'a chip that measures for nobody'
mistake $P 'period < u->chip->least_ms ? u->chip->least_ms : period' 'period' 'a chip read faster than it measures'
mistake $P 'u->next_ms - now_ms <= period' 'true' 'a raised rate that waits for the old one'
mistake $P '	u->next_ms = now_ms + period;
' '' 'the rate not kept'
mistake $P '((uint64_t)SENSOR_RETRY_MS << doubled)' '1' 'a dead chip asked all the time'
mistake $P '	u->failed = *n > 0 ? 0 : u->failed;' '	;' 'a chip that came back still counted as failed'
mistake $P 'u->failed > 0 && u->running == 0 && now_ms < u->next_ms' 'u->failed > 0' 'a chip that failed once never tried again'
mistake $P 'out[i].type <= HAKIOS_SENSOR_MAG' 'false' 'the samples in the chip'"'"'s axes'
mistake $T 'v[i] * s->scale * 1000 / 32768' 'v[i] * 1000 / 32768' 'gravity said an eighth of what it is'
echo "lga-sensors-test: $n mistakes, all caught"
