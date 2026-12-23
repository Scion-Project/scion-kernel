#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The sensor chips' files (drivers/input/sensors/chips) on this machine: each against a model of its chip (tools/sensors), on two wires
# moved by the software I2C master, under the address and undefined-behaviour sanitizers. Then the same with one mistake in
# each copy: every one has to fail. The models are ours, from the data sheets and descriptions docs/pixel10-sensors.md names: that the real
# chips answer the same is for the phone to say.
# usage: tools/sensor-chips-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
SRC=drivers/input/sensors/chips
mkdir -p "$tmp/kernel/sys"
cp userland/src/hakios.sensors.h "$tmp/kernel/sys/hakios.sensors.h"
build() {       # build <directory of the chips> <output> <more>
	cc -O1 -g -Wall -Wextra -Werror -Wno-missing-field-initializers $3 -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -I "$1" -I "$tmp/kernel" -I drivers/soc/i2c -I drivers/input/ssp/sensors -I tools tools/sensor_chips_test.c -o "$2" -lm
}
build $SRC "$tmp/test"
"$tmp/test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r $SRC "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("sensor-chips-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "sensor-chips-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "sensor-chips-test: caught: $4"
	rm -rf "$tmp/m$n"
}
I=hakios.icm45631.h
M=hakios.mmc5616.h
B=hakios.spl07.h
L=hakios.tmd3743.h
C=hakios.sensor_chip.h
mistake $C 'why == NULL && *id != chip->id' 'why == NULL && false' 'another chip taken for this one'
mistake $C '(was & ~mask) | (bits & mask)' 'bits & mask' 'the other bits of a register cleared'
mistake $I 'ICM45631_ACCEL_8G      0x2' 'ICM45631_ACCEL_8G      0x1' 'the accelerometer at another range than its samples say'
mistake $I 'ICM45631_GYRO_1000DPS  0x2' 'ICM45631_GYRO_1000DPS  0x1' 'the gyroscope at another range than its samples say'
mistake $I 'ICM45631_RATE_100HZ    0x9' 'ICM45631_RATE_100HZ    0xf' 'another rate than meant'
mistake $I 'b[2 * i] | b[2 * i + 1] << 8' 'b[2 * i + 1] | b[2 * i] << 8' 'the two bytes of a reading the wrong way round'
mistake $I '(32768 * 35)' '32768' 'the gyroscope in another unit than every other phone'"'"'s'
mistake $I 'raw[3] != ICM45631_NO_SAMPLE' 'true' 'no sample taken for the fastest turn there is'
mistake $I 'raw[0] != ICM45631_NO_SAMPLE' 'true' 'no sample taken for a fall of 8 g'
mistake $I 'ICM45631_START_MS       80' 'ICM45631_START_MS       50' 'the gyroscope read while it swings in'
mistake $I 's->empty < ICM45631_EMPTY' 'true' 'a chip without samples never said'
mistake $I 'gyro ? 12 : 6' 'gyro ? 12 : 4' 'one axis of the accelerometer not read'
mistake $I '		bus->wait_ms(bus->ctx, 1);
' '' 'the reset not waited for'
mistake $I '(was & ~mask) | bits' 'was | bits' 'a filter left as the kernel before had it'
mistake $I '{ 0xa4a6, 0x60, 0x20 }' '{ 0xa4a6, 0x60, 0x40 }' 'the gyroscope'"'"'s filter set to something else'
mistake $I '	const char *why = icm45631_reset(bus);' '	const char *why = NULL;' 'no reset'
mistake $M 'MMC5616_MEASURE        0x21' 'MMC5616_MEASURE        0x01' 'a measurement without set and reset'
mistake $M '		bus->wait_ms(bus->ctx, MMC5616_SET_MS);
' '' 'the set pulse not waited for'
mistake $M '		bus->wait_ms(bus->ctx, MMC5616_MEASURE_MS);
' '' 'the first measurement not waited for'
mistake $M 'b[6 + axis] >> 4' '(b[6 + axis] & 0xf)' 'the last four bits from the wrong half'
mistake $M '(16384 * 15)' '(4096 * 15)' 'the field four times too strong'
mistake $M 's->same >= MMC5616_STUCK' 'false' 'a dead chip taken for a field that holds still'
mistake $M '(raw - MMC5616_ZERO)' 'raw' 'the zero in the middle forgotten'
mistake $B 'SPL07_SCALE_X8          7864320' 'SPL07_SCALE_X8          3670016' 'the scale factor of another setting'
mistake $B 'SPL07_PRESSURE_4HZ_X8  0x23' 'SPL07_PRESSURE_4HZ_X8  0x22' 'another setting than the scale factor'
mistake $B '(uint32_t)(b[5] & 0xf) << 16' '(uint32_t)(b[5] >> 4) << 16' 'a coefficient from the wrong half of a byte'
mistake $B '(uint32_t)b[18] << 4 | b[19] >> 4, 12' '(uint32_t)b[18] << 4 | b[19] >> 4, 16' 'a coefficient that is never negative'
mistake $B 'b = spl07_step(b, p, s->c11)' 'b = spl07_step(b, t, s->c11)' 'the formula with a wrong power'
mistake $B 'SPL07_Q                 28' 'SPL07_Q                 12' 'readings cut too short'
mistake $B 's->c0 * 50' 's->c0 * 100' 'the temperature with c0 whole'
mistake $B '!(status & SPL07_PRESSURE_NEW)' 'false' 'the same pressure given twice'
mistake $B '(status & SPL07_BOTH_ALWAYS) != SPL07_BOTH_ALWAYS' 'false' 'a chip that sleeps taken for calm weather'
mistake $B 'ms >= SPL07_READY_MS' 'ms >= 1' 'the coefficients not waited for'
mistake $L 'TMD3743_REG_TRIGGER, 0 }' 'TMD3743_REG_TRIGGER, 0x55 }' 'the display waited for that sends nothing'
mistake $L 'TMD3743_REG_TRIGGER, 0x55 }, { TMD3743_REG_VSYNC, 0x40 }' 'TMD3743_REG_TRIGGER, 0x55 }, { TMD3743_REG_VSYNC, 0 }' 'in step with the display, its wire off'
mistake $L 'fix[TMD3743_CHANNELS - 1 - i]' 'fix[i]' 'the corrections in the wrong order'
mistake $L 'raw * 50 / (uint32_t)(50 - v)' 'raw * 50 / (uint32_t)(50 + v)' 'the corrections the wrong way'
mistake $L 'sum * (128 >> gain) / total_us' 'sum * 128 / total_us' 'lux that follows the gain'
mistake $L 'count[4] * (128 >> gain)' 'count[4] * 128' 'lux from the wide count that follows the gain'
mistake $L 'clear > 520 * green' 'false' 'a light far from daylight taken as daylight'
mistake $L ': 40;' ': 0;' 'daylight from the wide count alone'
mistake $L 'time->samples * time->sample_us) } }' '25000) } }' 'the time of the other way of measuring'
mistake $L '{ 1600, 1, 3266, 13800 }' '{ 1600, 1, 399, 13800 }' 'a sample in the lit part of the display'"'"'s pulse'
mistake $L 'top >= full && s->gain > 0' 'false' 'a full count taken for the light there is'
mistake $L '		s->gain++;' '		;' 'the gain never up again'
mistake $L 'lux < 0 ? 0' 'lux < 0 ? 7' 'a light below nothing'
mistake $L '{ -27257599, 26672212, 124899590' '{ 27257599, 26672212, 124899590' 'a weight without its sign'
mistake $L 'TMD3743_REG_LIGHT_DATA  0xfd' 'TMD3743_REG_LIGHT_DATA  0xfc' 'the light read from another place'
mistake $L 'types & SENSOR_BIT(HAKIOS_SENSOR_LIGHT) ? TMD3743_LIGHT : TMD3743_PROX' 'TMD3743_LIGHT' 'only proximity wanted, light measured'
mistake $L 'TMD3743_ON | (turn == TMD3743_LIGHT ? TMD3743_LIGHT_ON : TMD3743_PROX_ON)' 'TMD3743_ON | TMD3743_LIGHT_ON | TMD3743_PROX_ON' 'both at once'
mistake $L '(s->near && value > TMD3743_PROX_FAR)' 'false' 'near and far with nothing between'
mistake $L 'TMD3743_PROX_NEAR       1500' 'TMD3743_PROX_NEAR       1000' 'near too early'
mistake $L '++s->below == TMD3743_BELOW_BASE' '++s->below == 1' 'the baseline taken from one odd reading'
mistake $L '++s->below == TMD3743_BELOW_BASE' 'false' 'the baseline of another phone kept'
mistake $L '++s->nothing < TMD3743_NO_RESULT' 'true' 'a chip without results never said'
mistake $L '0xe0, 0x60' '0xff, 0x60' 'the factory trim lost'
mistake $L 'raw * 100 / (uint32_t)(100 - v)' 'raw' 'the correction of proximity left out'
mistake $L '.with_display = with_display, .types' '.types' 'the setting lost at the start'
echo "sensor-chips-test: $n mistakes, all caught"
