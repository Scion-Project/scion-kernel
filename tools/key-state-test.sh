#!/bin/sh
# SPDX-License-Identifier: MIT-0
# One polled key (drivers/input/keys/hakios.key_state.h, shared by the Galaxy S9's and the Pixel 10's keys) on this machine:
# tools/key_state_test.c built against it under the address and undefined-behaviour sanitizers, and run. Then the same test
# against copies of the header with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/key-state-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/key_state_test.c -o "$2"
}
build drivers/input/keys "$tmp/key_state_test"
"$tmp/key_state_test"

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	python3 - drivers/input/keys/hakios.key_state.h "$tmp/m$n/hakios.key_state.h" "$1" "$2" <<'PY'
import sys
path, out, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("key-state-test: the line of a mistake is not there exactly once: " + was)
open(out, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "key-state-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	echo "key-state-test: caught: $3"
}
mistake 'k->live = usable && !now;' 'k->live = usable;' 'a key held at the start believed'
mistake 'k->live = usable && !now;' 'k->live = !now;' 'a pin that is no key called live'
mistake 'k->last = now;
	k->live' 'k->last = false;
	k->live' 'the first look forgotten'
mistake 'k->held = false;' 'k->held = now;' 'a key held at the start called held'
mistake '	if (!k->usable) {
		return HAKIOS_KEY_NOTHING;
	}' '' 'a pin that is no key listened to'
mistake '		k->last = now;          /* one look: wait for a second that agrees */
		return HAKIOS_KEY_NOTHING;' '		k->last = now;' 'no debounce'
mistake '		k->last = now;          /* one look' '		/* one look' 'a change never taken'
mistake 'k->live = !now;
' 'k->live = true;
' 'a key still held believed'
mistake 'return now ? HAKIOS_KEY_NOTHING : HAKIOS_KEY_RELEASED;' 'return HAKIOS_KEY_RELEASED;' 'called released while held'
mistake 'if (now == k->held) {' 'if (now && k->held) {' 'a release said again at every look'
mistake 'k->held = now;
' 'k->held = true;
' 'a key that never comes up'
mistake 'return now ? HAKIOS_KEY_DOWN : HAKIOS_KEY_UP;' 'return now ? HAKIOS_KEY_UP : HAKIOS_KEY_DOWN;' 'up and down swapped'
mistake '	if (now) {
		k->presses++;
	}' '	k->presses++;' 'a release counted as a press'
echo "key-state-test: $n mistakes, all caught"
