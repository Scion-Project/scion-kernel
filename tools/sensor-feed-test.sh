#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How a phone's sensor samples reach iOS (drivers/input/sensors/hakios.sensor_feed.c, hakios.sensor_queue.h), on this
# machine, with the Galaxy S9's driver as the source (drivers/input/ssp: hakios.ssp_samples.c, hakios.ssp_dev.c). The files
# as they stand are built with tools/sensor_feed_test.c under the address and undefined-behaviour sanitizers and run through
# what the S9's hub sends and what programs do with /dev/hakios-sensors. What comes out has to be, to the letter,
# tools/sensor-feed/s9.txt: what the same test printed around the S9's driver at commit 1738d7cd, before that way was shared
# with other phones. Then the same with one mistake in each copy: every one has to differ.
# usage: tools/sensor-feed-test.sh            the test
#        tools/sensor-feed-test.sh --print D  what the files of the source tree D print (how s9.txt was made)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for h in kern/clock.h kern/locks.h kern/thread.h libkern/libkern.h mach/mach_time.h mach/mach_types.h pexpert/pexpert.h sys/conf.h \
    sys/param.h sys/errno.h sys/hakios.exynos_acpm.h sys/hakios.exynos_spi.h sys/hakios.input.h sys/proc.h sys/sysctl.h sys/systm.h \
    sys/uio.h sys/vnode.h sys/fcntl.h miscfs/devfs/devfs.h sys/hakios.exynos_soc.h sys/hakios.log.h sys/hakios.xnu.h \
    hakios.dev_strict.h hakios.exynos_gpio.h; do
	mkdir -p "$tmp/kernel/$(dirname $h)"
	echo '#include "sensor_feed_kernel.h"' > "$tmp/kernel/$h"
done
# (macOS's <errno.h> is its <sys/errno.h>, which the line above hid)
printf '#include_next <sys/errno.h>\n#include "sensor_feed_kernel.h"\n' > "$tmp/kernel/sys/errno.h"
cp userland/src/hakios.sensors.h "$tmp/kernel/sys/"
take() {        # take <source tree> <directory>: the files under test
	mkdir "$2"
	cp "$1"/drivers/input/ssp/hub/*.h "$1"/drivers/input/ssp/sensors/*.h "$1"/drivers/input/ssp/sensors/hakios.ssp_samples.c \
	    "$1"/drivers/input/ssp/hub/hakios.ssp_dev.c "$2/"
	if [ -d "$1/drivers/input/sensors" ]; then
		cp "$1"/drivers/input/sensors/hakios.sensor_* "$2/"
	fi
	# the reader inside the kernel is a thread's: this is the way to it, and to the count of lost samples
	echo "void test_selfread(uint32_t s) { selfread_run(s); } uint32_t test_lost(void) { return q_lost; }" >> "$2/hakios.ssp_dev.c"
}
build() {       # build <directory> <output> <more flags>
	cc -O1 -g -Wall -Wextra -Werror $3 -fsanitize=address,undefined \
	    -fno-sanitize-recover=all -I "$tmp/kernel" -I "$1" -I tools -I userland/src tools/sensor_feed_test.c "$1"/*.c -o "$2"
}
if [ "$1" = --print ]; then
	take "$2" "$tmp/d"
	build "$tmp/d" "$tmp/test" -Wno-unused-parameter
	"$tmp/test"
	exit
fi
take . "$tmp/right"
build "$tmp/right" "$tmp/test" -Wno-unused-parameter
"$tmp/test" > "$tmp/now.txt"
if ! diff tools/sensor-feed/s9.txt "$tmp/now.txt"; then
	echo "sensor-feed-test: the Galaxy S9's samples no longer reach iOS as they did" >&2
	exit 1
fi
echo "sensor-feed-test: $(wc -l < "$tmp/now.txt") lines, the same as the S9's driver printed before"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/right" "$tmp/m$n"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("sensor-feed-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-function"
	if timeout 60 "$tmp/m$n/test" > "$tmp/m$n/out" 2>/dev/null && cmp -s tools/sensor-feed/s9.txt "$tmp/m$n/out"; then
		echo "sensor-feed-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "sensor-feed-test: caught: $4"
	rm -rf "$tmp/m$n"
}
F=hakios.sensor_feed.c
Q=hakios.sensor_queue.h
D=hakios.ssp_dev.c
S=hakios.ssp_samples.c
mistake $Q 'q->head - q->tail >= SENSOR_QUEUE_SAMPLES' 'q->head - q->tail > SENSOR_QUEUE_SAMPLES' 'one sample more than the queue holds'
mistake $Q '		q->lost++;' '' 'a lost sample not counted'
mistake $Q '	q->tail = q->head;' '	q->tail = q->tail;' "a new reader given what came before it"
mistake $F '	if (open_now) {' '	if (1) {' 'samples kept for nobody'
mistake $F '		tap(sample);' '		(void)sample;' "the kernel's consumer not told"
mistake $F '			wakeup(&queue);' '' 'a sleeping reader left asleep'
mistake $F '		error = msleep(&queue, &feed_lock' '		lck_mtx_unlock(&feed_lock);
		error = msleep(&queue, &feed_lock' 'a reader asleep without the lock'
mistake $F '>= (user_ssize_t)sizeof(struct hakios_sensor_sample)' '> 0' 'half a sample read'
mistake $F 'r->period_ms < RATE_MS_LEAST ||' '' 'a period too short taken'
mistake $F '|| r->period_ms > RATE_MS_MOST' '' 'a period too long taken'
mistake $F '#define RATE_MS_LEAST           5' '#define RATE_MS_LEAST           6' 'the shortest period refused'
mistake $F 'type <= HAKIOS_SENSOR_PROXIMITY' 'type < HAKIOS_SENSOR_PROXIMITY' "the last sensor's rate taken for text"
mistake $F 'if (uio_resid(uio) < (user_ssize_t)sizeof(*r)) {' 'if (1) {' 'only the first rate of a write'
mistake $F '		have = sizeof(r);' '' 'the start of a line lost'
mistake $F 'text[i] < 0x20 ||' '' 'a control character in the log'
mistake $F '	uio_setresid(uio, 0);' '	(void)0;' 'a long line taken in part'
mistake $F '	source->rates_over();' '' 'the rates of a program that is gone kept'
mistake $F 'if (hakios_dev_open_check("/dev/hakios-sensors", programs) != 0) {' 'if (hakios_dev_open_check("/dev/hakios-sensors", programs) > 1) {' 'opened by anybody'
mistake $D '{ "shub", sensors_rate, sensors_rates_over }' '{ "sensors", sensors_rate, sensors_rates_over }' "another name in the S9's log"
mistake $D '		rate_pending |= 1ull << id;
	}
	lck_mtx_unlock' '	}
	lck_mtx_unlock' 'a rate asked for and never carried out'
mistake $S '		hakios_sensor_feed_post(&o);' '		hakios_sensor_feed_post(&o); hakios_sensor_feed_post(&o);' 'every sample twice'
mistake $S 'if (convert(s, &o)) {' 'if (convert(s, &o) || 1) {' 'a sample of no sensor iOS knows handed on'
echo "sensor-feed-test: $n mistakes, all caught"
