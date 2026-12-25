#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Suspend to idle, the rule (drivers/power/suspend/hakios.s2idle.h) with the Pixel 10's wake lines (lga/hakios.lga_wake.h), on this
# machine: tools/s2idle_test.c under the address and undefined-behaviour sanitizers. Then the same test against copies with one mistake
# in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/s2idle-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/ok"
cp drivers/power/suspend/hakios.s2idle.h drivers/power/suspend/lga/hakios.lga_wake.h drivers/input/hakios.lga_keys.h \
	drivers/input/hakios.key_state.h drivers/soc/lga/gpio/hakios.lga_pad.h "$tmp/ok/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/s2idle_test.c -o "$2"
}
build "$tmp/ok" "$tmp/s2idle_test"
"$tmp/s2idle_test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is> [file]
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp "$tmp"/ok/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/${4:-hakios.s2idle.h}" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("s2idle-test: the text of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "s2idle-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "s2idle-test: caught: $3"
	rm -rf "$tmp/m$n"
}
wake=hakios.lga_wake.h
mistake '{ 0x30, 0x33' '{ 0x31, 0x33' 'another pad for the power key' $wake
mistake '0x33, 0x34, 0x19' '0x34, 0x33, 0x19' 'the volume keys the wrong way round' $wake
mistake '0x19, 0x20 }' '0x20, 0x19 }' 'Wi-Fi taken for the modem' $wake
mistake '"the power key", false' '"the power key", true' 'a released key that wakes' $wake
mistake '"the modem", true, true' '"the modem", true, false' 'a sleep over a modem that calls' $wake
mistake '"the modem", true, true' '"the modem", false, true' 'a quiet modem that wakes' $wake
mistake '"Wi-Fi", true, false' '"Wi-Fi", true, true' 'Wi-Fi, whose line may stay up, that forbids every sleep' $wake
mistake 'S2IDLE_LOOK_MS          50u' 'S2IDLE_LOOK_MS          200u' 'looks too far apart for a short press'
mistake 'S2IDLE_LOOK_MS          50u' 'S2IDLE_LOOK_MS          10u' 'five times the wake-ups'
mistake 'S2IDLE_CONFIRM_MS       5u' 'S2IDLE_CONFIRM_MS       50u' 'the second look as late as the first'
mistake '== line[i].wakes_at' '!= line[i].wakes_at' 'the levels the wrong way round'
mistake 'bool some = false;' 'bool some = true;' 'all zeros taken for an answer' $wake
mistake 'function == UINT32_MAX' 'function == UINT32_MAX - 1' 'all ones taken for an answer' $wake
mistake 'pad[i].function != 0 || ' '' 'a function not taken for a sign of life' $wake
mistake 'pad[i].pull != 0 || ' '' 'a pull not taken for a sign of life' $wake
mistake ' || pad[i].level;' ';' 'a level not taken for a sign of life' $wake
mistake 'if (answered) {' 'if (answered || s->lines != 0) {' 'levels believed from a controller that does not answer'
mistake 'line[i].holds && ' '' 'a key held down that forbids every sleep'
mistake 'for_ms == 0 || ' '' 'a sleep of no length'
mistake 'lines == 0 || ' '' 'a sleep nothing ends but the clock'
mistake 'lines > S2IDLE_LINES || for_ms' 'for_ms' 'more lines than there is room for'
mistake ' || s2idle_refuse(line, lines, levels) != NULL' '' 'a sleep begun though refused'
mistake '.until_ms = now_ms + for_ms' '.until_ms = now_ms / 1000 + for_ms' 'an end that is past already'
mistake ' & ~s2idle_asking(line, lines, levels);
	return true' ';
	return true' 'a line that asked from the start wakes at once'
mistake 'asking & s->asked;' 'asking & s->armed;' 'one look believed'
mistake 's->asked = asking & s->armed;' 's->asked = asking;' 'a line that never let go wakes'
mistake 's->asked = asking & s->armed;' 's->asked |= asking & s->armed;' 'two looks that were not in a row believed'
mistake 's->armed |= ((1u << s->lines) - 1) & ~asking;' '' 'a line let go that stays deaf'
mistake 's->armed |= ((1u << s->lines) - 1) & ~asking;' 's->armed = ((1u << s->lines) - 1) & ~asking;' 'a line that asks disarmed by it'
mistake 's->by = i;' 's->by = 0;' 'always the power key'
mistake '		s->asked = 0;
' '' 'two looks with silence between them believed'
mistake '		s->silent++;' '' 'silence not said'
mistake 'return now_ms >= s->until_ms ?' 'return now_ms > s->until_ms ?' 'a last wait of no length'
mistake 's->asked != 0 ? S2IDLE_CONFIRM_MS' 's->asked == 0 ? S2IDLE_CONFIRM_MS' 'short waits while nothing asks'
mistake 'return s->until_ms - now_ms < wait ? (uint32_t)(s->until_ms - now_ms) : wait;' 'return wait;' 'a sleep longer than it may be'
echo "s2idle-test: $n mistakes, all caught"
