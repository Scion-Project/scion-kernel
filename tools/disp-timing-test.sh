#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The display core's timing arithmetic (drivers/display/core/hakios.disp_timing.h: a rate as a period, a pixel clock, a
# measured interval as one of the panel's rates, the filter that takes a rate, whether a frame fits the DSI link) on this
# machine: tools/disp_timing_test.c built against it under the address and undefined-behaviour sanitizers. Then the same
# test against copies of the header with one mistake in each: every one has to fail, or the test would not have caught
# that mistake.
# usage: tools/disp-timing-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/disp_timing_test.c -o "$2"
}
build drivers/display/core "$tmp/disp_timing_test"
"$tmp/disp_timing_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/display/core/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("disp-timing-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "disp-timing-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "disp-timing-test: caught: $4"
}
H=hakios.disp_timing.h
mistake $H 'return (uint32_t)((DISP_NS_PER_SEC + hz / 2u) / hz);' 'return (uint32_t)(DISP_NS_PER_SEC / hz);' 'a period rounded down'
mistake $H 'if (hz < DISP_HZ_MIN || hz > DISP_HZ_MAX) {' 'if (hz > DISP_HZ_MAX) {' 'a division by no rate'
mistake $H 'if (hz < DISP_HZ_MIN || hz > DISP_HZ_MAX) {' 'if (hz < DISP_HZ_MIN) {' 'a rate no panel has given a period'
mistake $H '#define DISP_HZ_MAX             240u' '#define DISP_HZ_MAX             239u' '240 Hz refused'
mistake $H 'return (uint64_t)htotal * vtotal * hz;' 'return (uint64_t)(htotal * vtotal * hz);' 'the pixel clock worked out in 32 bits'
mistake $H 'return (uint64_t)htotal * vtotal * hz;' 'return (uint64_t)htotal * vtotal * (hz != 0);' 'the pixel clock of one refresh a second'
mistake $H '#define DISP_HZ_TOLERANCE_DIV   8u' '#define DISP_HZ_TOLERANCE_DIV   2u' 'a window so wide that 12 ms is 120 Hz'
mistake $H '#define DISP_HZ_TOLERANCE_DIV   8u' '#define DISP_HZ_TOLERANCE_DIV   9u' 'a window a little narrow'
mistake $H 'period_ns >= want - slack && period_ns <= want + slack) {' 'period_ns > want - slack && period_ns <= want + slack) {' 'the short edge left out'
mistake $H 'period_ns >= want - slack && period_ns <= want + slack) {' 'period_ns >= want - slack && period_ns < want + slack) {' 'the long edge left out'
mistake $H 'period_ns >= want - slack && period_ns <= want + slack) {' 'period_ns >= want - slack) {' 'anything longer taken for the rate'
mistake $H 'if (want != 0 && period_ns' 'if (period_ns' 'a rate no panel has matched by no time'
mistake $H 'for (uint32_t i = 0; i < count; i++) {' 'for (uint32_t i = 0; i <= count; i++) {' 'more rates read than there are'
mistake $H '#define DISP_HZ_AGREE           3u ' '#define DISP_HZ_AGREE           2u ' 'a rate taken on two intervals'
mistake $H '#define DISP_HZ_AGREE           3u ' '#define DISP_HZ_AGREE           4u ' 'a rate not taken on three'
mistake $H '		f->candidate = 0;
		f->run = 0;
		return f->hz;' '		return f->hz;' 'a run not broken by an interval that is no rate'
mistake $H '		f->candidate = 0;
		f->run = 0;
		return f->hz;' '		f->candidate = 0;
		f->run = 0;
		f->hz = 0;
		return f->hz;' 'the rate lost on a stall'
mistake $H '		f->candidate = hz;
		f->run = 0;' '		f->candidate = hz;' 'a run carried over to another rate'
mistake $H '	if (f->run < DISP_HZ_AGREE) {
		f->run++;
	}' '	f->run++;' 'a run that grows without end'
mistake $H 'uint64_t need = (uint64_t)width * height * bpp_x16 / 16u * hz;' 'uint64_t need = (uint64_t)width * height * bpp_x16 * hz;' 'sixteenths of a bit taken for bits'
mistake $H 'uint64_t need = (uint64_t)width * height * bpp_x16 / 16u * hz;' 'uint64_t need = (uint64_t)width * height * bpp_x16 / 16u * (hz != 0);' 'one frame a second counted'
mistake $H 'uint64_t have = (uint64_t)mbps * 1000000ull * lanes;' 'uint64_t have = (uint64_t)mbps * 1000000ull * (lanes != 0);' 'one lane counted'
mistake $H 'return need <= have - have / 10u;' 'return need <= have;' 'the whole link given to the picture'
mistake $H 'return need <= have - have / 10u;' 'return need < have - have / 10u;' 'a frame that exactly fits refused'
mistake $H 'if (width == 0 || height == 0 || bpp_x16 == 0 || hz == 0 || have == 0) {' 'if (have == 0) {' 'no picture said to fit'
echo "disp-timing-test: $n mistakes, all caught"
