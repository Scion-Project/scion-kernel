#!/bin/sh
# SPDX-License-Identifier: MIT-0
# When a frame is sent to a command-mode panel (drivers/display/core/hakios.disp_pacing.h: the display core's refresh
# clock - the panel's tearing-effect pulse, measured, or a timer - and its decision to start a frame) on this machine:
# tools/disp_pacing_test.c built against it under the address and undefined-behaviour sanitizers and run against a panel
# that pulses on its own clock and a controller whose frames take time. Then the same test against copies of the headers
# with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/disp-pacing-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/disp_pacing_test.c -o "$2"
}
build drivers/display/core "$tmp/disp_pacing_test"
"$tmp/disp_pacing_test"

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
    sys.exit("disp-pacing-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "disp-pacing-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "disp-pacing-test: caught: $4"
}
H=hakios.disp_pacing.h
mistake $H 'p->source = p->plain ? DISP_VSYNC_TIMER : DISP_VSYNC_HUNT;' 'p->source = DISP_VSYNC_HUNT;' 'the pulse looked for although the plain way was asked'
mistake $H 'p->on_demand = !p->plain;' 'p->on_demand = true;' 'the plain way waiting for presents'
mistake $H '	p->plain = true;
	p->on_demand = false;
	disp_pacing_hunt(p);' '	p->plain = true;
	p->on_demand = false;' 'the plain way still looking for the pulse it had begun to look for'
mistake $H 'p->period_ns = period != 0 ? period : disp_period_ns(60);' 'p->period_ns = period;' 'no period at all for a rate no panel has'
mistake $H '	*p = (struct disp_pacing){ 0 };
	p->period_ns' '	*p = (struct disp_pacing){ 0 };
	p->on_demand = true;
	p->period_ns' 'nothing shown until somebody presents'
mistake $H '	if (period != 0) {
		p->period_ns = period;
	}
	disp_pacing_hunt(p);' '	p->period_ns = period;
	disp_pacing_hunt(p);' 'a rate no panel has set as no period'
mistake $H '	if (period != 0) {
		p->period_ns = period;
	}
	disp_pacing_hunt(p);' '	if (period != 0) {
		p->period_ns = period;
	}' 'the pulse not looked for again when the rate is set'
mistake $H '	p->on_demand = !p->plain;
	p->dirty = true;' '	p->on_demand = !p->plain;' 'a present that shows nothing'
mistake $H '	p->on_demand = !p->plain;
	p->dirty = true;' '	p->dirty = true;' 'a frame every refresh although somebody presents'
mistake $H '	if (on && p->asleep) {
		p->dirty = true;' '	if (on && p->asleep) {' 'nothing sent when the display comes back'
mistake $H '		p->busy = false;
		p->busy_vsyncs = 0;
		p->primed = false;' '		p->primed = false;' 'the first frame after waking held by one lost in the sleep'
mistake $H '		p->primed = false;
		disp_pacing_hunt(p);' '		p->primed = false;' 'the pulse not looked for again after waking'
mistake $H '	if (on && p->asleep) {' '	if (on) {' 'told on while on, everything started over'
mistake $H '	p->asleep = !on;' '	p->asleep = false;' 'frames started while the display is off'
mistake $H 'if ((events & DISP_EV_TE) && p->source != DISP_VSYNC_TIMER) {' 'if (events & DISP_EV_TE) {' 'the timer measuring its own looks as the pulse'
mistake $H '				p->period_ns = disp_period_ns(hz);
				p->source = DISP_VSYNC_TE;' '				p->source = DISP_VSYNC_TE;' 'the rate measured not taken as the period'
mistake $H '				p->period_ns = disp_period_ns(hz);
				p->source = DISP_VSYNC_TE;' '				p->period_ns = disp_period_ns(hz);' 'the pulse measured and never used'
mistake $H 'now_ns - p->te_seen_ns, disp_pacing_rates' 'now_ns - p->last_te_ns, disp_pacing_rates' 'the rate measured from when the pulse was due, not when it was seen'
mistake $H 'if (!in_step || p->period_ns != period) {' 'if (!in_step && p->period_ns != period) {' 'the first pulse timed from nothing'
mistake $H 'p->last_te_ns = due - period / DISP_TE_CREEP_DIV;' 'p->last_te_ns = due;' 'the looks not creeping: a fast panel runs away'
mistake $H 'p->last_te_ns = due - period / DISP_TE_CREEP_DIV;' 'p->last_te_ns = due > now_ns ? due : now_ns;' 'the looks timed from when the pulse was seen: later every refresh'
mistake $H 'p->last_te_ns = now_ns - period / DISP_TE_LOOK_DIV;' 'p->last_te_ns = now_ns + period / DISP_TE_LOOK_DIV;' 'a pulse seen late taken for later still'
mistake $H '#define DISP_TE_CREEP_DIV       64u ' '#define DISP_TE_CREEP_DIV       1024u ' 'a creep slower than a panel a little fast'
mistake $H '		p->te_seen_ns = now_ns;
		p->te_missed = 0;' '		p->te_seen_ns = now_ns;' 'missed pulses never forgiven'
mistake $H '		p->te_missed = 0;
		p->te_looks = 0;
		if (p->source == DISP_VSYNC_TE) {
			return true;
		}' '		p->te_missed = 0;
		p->te_looks = 0;
		if (p->source == DISP_VSYNC_TE) {
			return false;
		}' 'a pulse that is not a refresh'
mistake $H '		p->te_looks++;
		if (now_ns' '		if (now_ns' 'every pulse taken as seen at the first look'
mistake $H '			if (++p->te_missed >= DISP_TE_LOST) {
				disp_pacing_hunt(p);' '			if (++p->te_missed >= DISP_TE_LOST && false) {
				disp_pacing_hunt(p);' 'a pulse that stopped waited for for ever'
mistake $H '#define DISP_TE_LOST            4u ' '#define DISP_TE_LOST            1u ' 'one pulse missed taken for the pulse lost'
mistake $H '				p->last_vsync_ns = now_ns;
				return true;' '				p->last_vsync_ns = now_ns;
				return false;' 'no frame at the moment the timer takes over'
mistake $H '	if (p->source == DISP_VSYNC_TE) {
		return false;
	}
	if (!p->primed' '	if (!p->primed' 'the timer running under the pulse: two clocks'
mistake $H 'if (!p->primed || now_ns - p->last_vsync_ns >= p->period_ns) {' 'if (!p->primed || now_ns - p->last_vsync_ns > 0) {' 'every look a refresh'
mistake $H '? now_ns :
		    p->last_vsync_ns + p->period_ns;' '? now_ns :
		    now_ns;' 'the timer losing what each look was late by'
mistake $H 'p->last_vsync_ns = (!p->primed || now_ns - p->last_vsync_ns >= 2ull * p->period_ns) ? now_ns :' 'p->last_vsync_ns = !p->primed ? now_ns :' 'time lost made up with a burst of frames'
mistake $H 'if (p->source == DISP_VSYNC_HUNT && ++p->hunted >= DISP_HUNT_VSYNCS) {' 'if (p->source == DISP_VSYNC_HUNT && ++p->hunted >= DISP_HUNT_VSYNCS && false) {' 'the pulse looked for for ever'
mistake $H '	if (events & DISP_EV_UNDERRUN) {
		p->underruns++;
	}' '' 'underruns not counted'
mistake $H 'if (p->busy && ((events & DISP_EV_FRAME_DONE) || frame_count != p->count_at_start)) {' 'if (p->busy && (events & DISP_EV_FRAME_DONE)) {' 'the frame counter not taken as a frame done'
mistake $H 'if (p->busy && ((events & DISP_EV_FRAME_DONE) || frame_count != p->count_at_start)) {' 'if (p->busy && frame_count != p->count_at_start) {' 'the frame-done report not taken'
mistake $H 'if (p->busy && ((events & DISP_EV_FRAME_DONE) || frame_count != p->count_at_start)) {' 'if (p->busy) {' 'every frame taken as done at the next look'
mistake $H '	if (p->asleep) {
		return false;
	}
	vsync' '	vsync' 'frames started while asleep'
mistake $H '	if (p->paused || (p->on_demand && !p->dirty && !p->offered)) {
		return false;
	}' '' 'a frame every refresh whoever presents'
mistake $H '		if (p->busy_vsyncs < DISP_STALL_VSYNCS) {
			return false;
		}
		p->forced++;' '		p->forced++;' 'a frame started over the one before'
mistake $H '		if (p->busy_vsyncs < DISP_STALL_VSYNCS) {
			return false;
		}
		p->forced++;' '		return false;' 'one frame never reported, and no frame ever again'
mistake $H '#define DISP_STALL_VSYNCS       4u ' '#define DISP_STALL_VSYNCS       2u ' 'a frame given two refreshes, not four'
mistake $H '	p->busy = true;
	p->busy_vsyncs = 0;
	p->dirty = false;' '	p->busy = true;
	p->busy_vsyncs = 0;' 'one present shown every refresh after'
mistake $H '	p->busy = true;
	p->busy_vsyncs = 0;
	p->dirty = false;' '	p->busy = true;
	p->dirty = false;' 'the refreshes a frame has had carried over to the next'
mistake $H '	p->count_at_start = frame_count;' '' 'a frame held to the counter of the first'
mistake $H 'return now_ns + (uint64_t)p->period_ns * DISP_SLEEP_PERIODS;' 'return now_ns + DISP_HUNT_POLL_NS;' 'a display that is off looked at two thousand times a second'
mistake $H '		next = now_ns + DISP_HUNT_POLL_NS;' '		next = now_ns + p->period_ns;' 'the pulse looked for once a refresh: its rate cannot be told'
mistake $H '		next = p->last_te_ns + (uint64_t)p->period_ns * (p->te_missed + 1u) + p->period_ns / DISP_TE_LOOK_DIV;' '		next = p->last_te_ns + (uint64_t)p->period_ns * (p->te_missed + 1u) - p->period_ns / DISP_TE_LOOK_DIV;' 'the look before the pulse is due'
mistake $H '		next = p->last_te_ns + (uint64_t)p->period_ns * (p->te_missed + 1u) + p->period_ns / DISP_TE_LOOK_DIV;' '		next = p->last_te_ns + (uint64_t)p->period_ns + p->period_ns / DISP_TE_LOOK_DIV;' 'a missed pulse looked for in the past'
mistake $H '			next = now_ns + p->period_ns / DISP_TE_RETRY_DIV;' '			next = now_ns + p->period_ns / 2u;' 'a pulse that is late looked for half a period on'
mistake $H '		next = p->last_vsync_ns + p->period_ns;' '		next = now_ns + p->period_ns;' 'the timer a look late every refresh'
mistake $H 'return next < now_ns + DISP_TICK_MIN_NS ? now_ns + DISP_TICK_MIN_NS : next;' 'return next;' 'a look asked for in the past'
echo "disp-pacing-test: $n mistakes, all caught"
