#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What iOS asks of a vibration motor and what the motor is asked in turn (drivers/haptic/hakios.haptic_request.h, shared by the
# Galaxy S9's motor and the Pixel 10's) on this machine: tools/haptic_request_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. Then the same test against copies of the header with one mistake in each: every one
# has to fail, or the test would not have caught that mistake.
# usage: tools/haptic-request-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/haptic_request_test.c -o "$2"
}
build drivers/haptic "$tmp/haptic_request_test"
"$tmp/haptic_request_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/haptic/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("haptic-request-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "haptic-request-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "haptic-request-test: caught: $4"
}
H=hakios.haptic_request.h
mistake $H 'return asked == 0 ? l->cap_default : asked > HAPTIC_FULL ? HAPTIC_FULL : asked;' 'return asked == 0 ? l->cap_default : asked;' 'a cap over full kept'
mistake $H 'return asked == 0 ? l->cap_default : asked > HAPTIC_FULL' 'return asked == 0 ? l->cap_default + 1 : asked > HAPTIC_FULL' 'another cap than the default when none is asked for'
mistake $H 'return asked > l->run_ms_hard ? l->run_ms_hard : asked' 'return asked > l->run_ms_hard ? asked : asked' 'a run longer than the hardest limit'
mistake $H 'asked < l->run_ms_least ? l->run_ms_least : asked;' 'asked;' 'a run shorter than the least'
mistake $H '		return l->run_ms_default;' '		return l->run_ms_hard;' 'the longest run when none is asked for'
mistake $H 'floor = l->floor < cap ? l->floor : cap;' 'floor = l->floor;' 'the floor above the cap'
mistake $H 'peak = peak > HAPTIC_SAMPLE ? HAPTIC_SAMPLE : peak;
	s = (uint32_t)((uint64_t)peak * HAPTIC_FULL / HAPTIC_SAMPLE);' 's = (uint32_t)((uint64_t)peak * HAPTIC_FULL / 65536u);' 'half the strength asked for'
mistake $H 'return s < floor ? floor : s > cap ? cap : s;' 'return s < floor ? floor : s;' 'the cap not kept'
mistake $H 'return s < floor ? floor : s > cap ? cap : s;' 'return s < floor / 2 ? floor : s > cap ? cap : s;' 'a tap too weak to feel'
mistake $H 'samples[i] < 0 ? (uint32_t)(-(int32_t)samples[i]) : (uint32_t)samples[i];' 'samples[i] < 0 ? 0u : (uint32_t)samples[i];' 'the negative half of a wave not heard'
mistake $H 'peak = v > peak ? v : peak;' 'peak = v;' 'the last sample taken for the loudest'
mistake $H 'heard_us <= now_us && now_us - heard_us < l->active_us' '(heard_us > now_us || now_us - heard_us < l->active_us)' 'a write from the future starting the motor'
mistake $H 'now_us - heard_us < l->active_us' 'now_us - heard_us <= l->active_us' 'held a step too long'
mistake $H 'heard_us != 0 && heard_us <= now_us' 'heard_us <= now_us' 'the time of nothing heard taken for a time'
mistake $H '	    now_us >= s->rest_until_us && peak' '	    peak' 'no rest after a cut'
mistake $H ' && peak > l->silent_below;' ' && peak > 0;' 'silence starting the motor'
mistake $H 'now_us - s->on_since_us >= run_us) {' 'now_us - s->on_since_us > run_us) {' 'a run cut a step late'
mistake $H 's->rest_until_us = now_us + run_us;' 's->rest_until_us = now_us + run_us / 2;' 'half the rest'
mistake $H '		s->on = false;
		s->cuts++;' '		s->on = false;' 'cuts not counted'
mistake $H '	if (!s->on) {
		s->on = true;
		s->on_since_us = now_us;' '	{
		s->on = true;
		s->on_since_us = now_us;' 'every step taken for the start of a run: never cut'
mistake $H '	if (!wanted) {
		s->on = false;' '	if (!wanted) {' 'a run that ended still counted as on'
mistake $H 'haptic_strength(l, peak, haptic_cap(l, s->cap));' 'haptic_strength(l, peak, HAPTIC_FULL);' 'the driver cap not asked'
mistake $H 'out.strength = out.strength > cap ? cap : out.strength;' '(void)cap;' 'an effect past the cap'
mistake $H 'out.ms = out.ms > run_ms ? run_ms : out.ms;' '(void)run_ms;' 'an effect past the cut'
echo "haptic-request-test: $n mistakes, all caught"
