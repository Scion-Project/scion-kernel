#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Google's watchdog block as the Pixel 10's kernel uses it (drivers/soc/lga/watchdog/hakios.google_wdt.h) on this machine:
# tools/google_wdt_test.c, a model of the block, built against it under the address and undefined-behaviour sanitizers.
# Then the same test against copies of the header with one mistake in each: every one has to fail.
# usage: tools/google-wdt-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/google_wdt_test.c -o "$2"
}
build drivers/soc/lga/watchdog "$tmp/google_wdt_test"
"$tmp/google_wdt_test"

n=0
H=hakios.google_wdt.h
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/soc/lga/watchdog/$H "$tmp/m$n/"
	python3 - "$tmp/m$n/$H" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("google-wdt-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "google-wdt-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "google-wdt-test: caught: $3"
}
mistake '#define GWDT_VALUE              0x0cu' '#define GWDT_VALUE              0x04u' 'the time written to another register'
mistake '#define GWDT_ACTION_RESET       (1u << 3)' '#define GWDT_ACTION_RESET       (1u << 4)' 'another bit for the reset'
mistake '#define GWDT_UNLOCK             0x00c0ffeeu' '#define GWDT_UNLOCK             0x00c0ffefu' 'a wrong key'
mistake '#define GWDT_LOCK               0u' '#define GWDT_LOCK               0x00c0ffeeu' 'never locked again'
mistake '#define GWDT_HZ                 38400000u' '#define GWDT_HZ                 24576000u' 'another clock: the end comes too early'
mistake '#define GWDT_MIN_S              10u ' '#define GWDT_MIN_S              1u ' 'a second taken as a time'
mistake '#define GWDT_MAX_S              100u' '#define GWDT_MAX_S              200u' 'a time that does not fit in 32 bits taken'
mistake 'secs < GWDT_MIN_S || secs > GWDT_MAX_S' 'secs <= GWDT_MIN_S || secs > GWDT_MAX_S' 'the shortest time refused'
mistake 'secs < GWDT_MIN_S || secs > GWDT_MAX_S' 'secs < GWDT_MIN_S || secs >= GWDT_MAX_S' 'the longest time refused'
mistake 'w->rd(w->ctx, GWDT_ID) != GWDT_ID_IS' 'w->rd(w->ctx, GWDT_ID) == 0' 'any block taken for a watchdog'
mistake 'if ((w->rd(w->ctx, GWDT_CONTROL) & GWDT_UNLOCKED) == 0) {' 'if (0) {' 'the key'\''s answer not looked at'
mistake '	if (w->reload == 0) {
		return;
	}
' '' 'one that is not armed is fed'
mistake '	w->wr(w->ctx, GWDT_VALUE, w->reload);
	w->wr(w->ctx, GWDT_CONTROL, w->rd(w->ctx, GWDT_CONTROL) | want);' '	w->wr(w->ctx, GWDT_CONTROL, w->rd(w->ctx, GWDT_CONTROL) | want);
	w->wr(w->ctx, GWDT_VALUE, w->reload);' 'started on the time the boot loader left'
mistake 'w->rd(w->ctx, GWDT_CONTROL) | want' 'want' 'the block'\''s other bits lost'
mistake 'w->rd(w->ctx, GWDT_CONTROL) | want' 'w->rd(w->ctx, GWDT_CONTROL) | GWDT_ENABLE' 'its end is an interrupt, not a restart'
mistake 'w->rd(w->ctx, GWDT_CONTROL) | want' 'w->rd(w->ctx, GWDT_CONTROL) | GWDT_ACTION_RESET' 'never started'
mistake '(want | GWDT_UNLOCKED)) != want' 'GWDT_ENABLE) == 0' 'a wrong end not noticed'
mistake '		return gwdt_stop(w) ? "it did not start" : "it did not start as asked, nor stop";' '		return "it did not start";' 'left counting after a bad start'
mistake 'GWDT_CONTROL) & ~GWDT_ENABLE);' 'GWDT_CONTROL) | GWDT_ENABLE);' 'a stop that starts it'
mistake 'static inline int
gwdt_stop(struct gwdt *w)
{
	w->reload = 0;
' 'static inline int
gwdt_stop(struct gwdt *w)
{
' 'a stopped one still fed'
mistake 'return (w->rd(w->ctx, GWDT_CONTROL) & GWDT_ENABLE) == 0;' 'return 1;' 'a stop that did not work called done'
echo "google-wdt-test: all $n mistakes were caught"
