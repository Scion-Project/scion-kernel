#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Finished surfaces shown as they are (drivers/display/core/hakios.disp_flip.h: which may be shown, which one nobody reads
# any more) and the panel's lower rate while nothing moves (hakios.disp_idle.h) on this machine: tools/disp_flip_test.c
# built against them and the pacer under the address and undefined-behaviour sanitizers and run against a controller that
# reads a surface while it sends it and a drawer with two surfaces. Then the same test against copies of the headers with
# one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/disp-flip-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/disp_flip_test.c -o "$2"
}
build drivers/display/core "$tmp/disp_flip_test"
"$tmp/disp_flip_test"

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
    sys.exit("disp-flip-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "disp-flip-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
	echo "disp-flip-test: caught: $4"
}
F=hakios.disp_flip.h
# handing in
mistake $F 'if (frame->phys == 0 || frame->cookie == 0) {' 'if (frame->cookie == 0) {' 'a surface without an address'
mistake $F 'if (frame->phys == 0 || frame->cookie == 0) {' 'if (frame->phys == 0) {' 'a surface without a name'
mistake $F '	if (f->off) {
		return DISP_FLIP_OFF;
	}
' '' 'a surface taken after this way was given up'
mistake $F 'if (f->next.cookie != 0 || f->says_n + DISP_FLIP_SAYS_EACH > DISP_FLIP_SAYS) {' 'if (f->says_n + DISP_FLIP_SAYS_EACH > DISP_FLIP_SAYS) {' 'one that waits overwritten and never given back'
mistake $F 'if (f->next.cookie != 0 || f->says_n + DISP_FLIP_SAYS_EACH > DISP_FLIP_SAYS) {' 'if (f->next.cookie != 0) {' 'what a slow caller is told lost'
mistake $F '	f->next = *frame;
	f->undrawn = 0;' '	f->next = *frame;' 'the wait of the one before counted against the next'
# showing
mistake $F 'return !f->off && f->next.cookie != 0 && f->held_n == 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);' 'return !f->off && f->next.cookie != 0 && f->held_n == 0 && (drawn || true);' 'shown before it is drawn'
mistake $F 'return !f->off && f->next.cookie != 0 && f->held_n == 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);' 'return !f->off && f->next.cookie != 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);' 'a third shown while the first is held'
mistake $F 'return !f->off && f->next.cookie != 0 && f->held_n == 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);' 'return !f->off && f->next.cookie != 0 && f->held_n == 0 && drawn;' 'waited for for ever'
mistake $F 'return !f->off && f->next.cookie != 0 && f->held_n == 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);' 'return !f->off && f->held_n == 0 && (drawn || f->undrawn >= DISP_FLIP_UNDRAWN);' 'nothing shown as if it were a surface'
mistake $F '		disp_flip_hold(f);
		f->shown = f->next.cookie;' '		f->shown = f->next.cookie;' 'the one before forgotten'
mistake $F '		f->next = (struct disp_flip_frame){ 0 };
		f->leaving = false;' '		f->next = (struct disp_flip_frame){ 0 };' 'a copy that was never sent taken for shown'
mistake $F '		f->next = (struct disp_flip_frame){ 0 };
		f->leaving = false;' '		f->leaving = false;' 'the same surface shown twice'
mistake $F '		f->unfinished += drawn ? 0 : 1;' '		f->unfinished += drawn ? 1 : 0;' 'the finished ones counted as unfinished'
mistake $F '		disp_flip_tell(f, f->shown, DISP_FLIP_SHOWN);' '' 'nobody told that it is shown'
mistake $F '	} else if (f->leaving) {
		disp_flip_hold(f);' '	} else if (f->leaving) {' 'the last one never given back when copying takes over'
mistake $F '	} else if (f->leaving) {' '	} else {' 'the one shown given up at any frame'
# giving back
mistake $F '	f->shown = 0;
	f->fresh = true;' '	disp_flip_let_go(f);
	f->shown = 0;
	f->fresh = true;' 'given back as soon as the next is started'
mistake $F 'if (f->held_n != 0 && (began || (ended && now_ns - f->started_ns >= period_ns / 2u))) {' 'if (f->held_n != 0 && (began || (ended && now_ns + period_ns != 0))) {' 'the end of the frame before taken for a proof'
mistake $F 'if (f->held_n != 0 && (began || (ended && now_ns - f->started_ns >= period_ns / 2u))) {' 'if (f->held_n != 0 && (began || (ended && now_ns + period_ns == 0))) {' 'the end of a frame no proof'
mistake $F 'if (f->held_n != 0 && (began || (ended && now_ns - f->started_ns >= period_ns / 2u))) {' 'if (f->held_n != 0 && (began || ended) && now_ns - f->started_ns >= period_ns / 2u) {' 'the beginning of a frame no proof'
mistake $F '		disp_flip_tell(f, f->held[i], DISP_FLIP_GONE);' '' 'given back and nobody told'
mistake $F '	f->held_n = 0;' '	f->held_n = f->held_n;' 'given back again and again'
mistake $F '		f->started_ns = now_ns;
		disp_flip_tell' '		disp_flip_tell' 'the proof timed from the frame before'
# giving up
mistake $F '&& ++f->unproven >= DISP_FLIP_STALL) {' '&& ++f->unproven >= 1000000u) {' 'never given up'
mistake $F 'if (f->held_n != 0 && !f->fresh && ++f->unproven' 'if (f->held_n != 0 && ++f->unproven' 'the refresh it was started at counted'
mistake $F '	f->off = true;' '' 'given up and gone on with'
mistake $F 'disp_flip_tell(f, f->next.cookie, DISP_FLIP_REFUSED);' 'disp_flip_tell(f, f->next.cookie, DISP_FLIP_GONE);' 'a frame that was never shown not drawn another way'
mistake $F '		if (f->unproven >= DISP_FLIP_LET_GO) {
			disp_flip_let_go(f);
		}' '' 'surfaces kept for ever'
mistake $F '		if (f->unproven >= DISP_FLIP_LET_GO) {' '		if (f->off) {' 'given back at once when given up'
mistake $F 'return f->off && !was_off;' 'return f->off && (was_off || !was_off);' 'said again at every refresh'
# the display service's own buffer
mistake $F 'disp_flip_tell(f, f->next.cookie, DISP_FLIP_GONE);' '' 'the one that waited never given back when a copy comes'
mistake $F 'f->leaving = f->shown != 0;' 'f->leaving = false;' 'the one shown never given back when a copy comes'
mistake $F 'return f->next.cookie == 0 && f->held_n == 0;' 'return f->held_n == 0;' 'drawn on while one waits'
mistake $F 'return f->next.cookie == 0 && f->held_n == 0;' 'return f->next.cookie == 0;' 'drawn into while it is read'
mistake $F 'return f->held_n != 0 && f->unproven == 0 && !f->off;' 'return f->held_n > 9;' 'given back a whole refresh late: half the rate'
mistake $F 'return f->held_n != 0 && f->unproven == 0 && !f->off;' 'return f->held_n < 9;' 'a look every millisecond'
I=hakios.disp_idle.h
mistake $I '	if (wanted || sending) {' '	if (wanted) {' 'a frame being sent no sign of life'
mistake $I '	if (wanted || sending) {' '	if (sending) {' 'a frame wanted no sign of life'
mistake $I 'i->changing || sending ||' 'i->changing ||' 'the panel told while a frame is sent'
mistake $I 'i->changing || sending ||' 'sending ||' 'the panel told twice'
mistake $I '|| i->full_hz <= i->idle_hz)' ')' 'a rate no lower asked for'
mistake $I 'if (i->idle_hz == 0 || i->changing' 'if (i->changing' 'an idle rate nobody asked for'
mistake $I 'now_ns - i->last_ns >= i->after_ns' 'now_ns - i->last_ns >= i->after_ns / 2' 'sooner than asked'
mistake $I 'return i->full_hz;' 'return i->idle_hz;' 'never back to the full rate'
mistake $I 'i->low = hz < i->full_hz;' 'i->low = hz > i->full_hz;' 'the low rate forgotten'
mistake $I '		i->idle_hz = 0;' '' 'a panel that refuses asked for ever'
mistake $I '	i->full_hz = hz;
	i->low = false;' '	i->full_hz = hz;' 'the full rate set by somebody taken for the low one'
P=hakios.disp_pacing.h
mistake $P '&& !p->dirty && !p->offered)) {' '&& !p->dirty)) {' 'a surface offered not started'
mistake $P '	if (p->paused || ' '	if (' 'a frame sent while the panel is told its rate'
mistake $P '	p->offered = false;' '' 'a surface offered started again'
echo "disp-flip-test: $n mistakes, all caught"
