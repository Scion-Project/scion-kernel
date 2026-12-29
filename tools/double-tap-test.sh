#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Double tap to wake (drivers/input/touch/hakios.double_tap.h, which the ios-27 kernel's bsd/dev/starlte_touch.c takes
# through profiles/ios-27.copy) on this machine: tools/double_tap_test.c under the address and undefined-behaviour
# sanitizers. Then the same test against copies of the header each with one rule broken on purpose: every one must fail.
# usage: tools/double-tap-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/double_tap_test.c -o "$tmp/double_tap_test"
"$tmp/double_tap_test"

# broken on purpose: name|sed expression on the header
h=drivers/input/touch/hakios.double_tap.h
mkdir -p "$tmp/drivers/input/touch" "$tmp/tools"
cp tools/double_tap_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "double-tap: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/double_tap_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "double-tap: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
a long press is a tap|s/ || now_ms - t->down_ms > DTAP_TAP_MS//
any pause will do|s/ \&\& now_ms - t->end_ms <= DTAP_PAUSE_MS//
taps anywhere on the glass|s/ \&\& dtap_near(x, y, t->end_x, t->end_y, DTAP_APART_PX)//
a swipe is a tap|s/t->bad = t->bad || !dtap_near.*$/(void)0;/
one direction only|s/dx < within \&\& -dx < within/dx < within/
two fingers are a tap|s/t->bad = t->down != 0;/t->bad = false;/
one tap is enough|s/if (!t->one) {/if (0) {/
three taps wake twice|s/t->one = false;$/(void)0;/
the wake is pressed on a lit screen|s/return screen_off ? DTAP_WAKE : DTAP_TAKEN;/return DTAP_WAKE;/
a finger changes sides when the screen comes on|s/if (!(t->dark \& bit)) {/if (!(t->dark \& bit) || !screen_off) {/
taken on a lit screen|s/ \&\& screen_off \&\& wanted) {/ \&\& wanted) {/
dt2w=0 is not asked|s/ \&\& screen_off \&\& wanted) {/ \&\& screen_off \&\& (wanted || true)) {/
a touch of iOS's between two taps|s/t->one = false;  .*$/(void)0;/
a finger is dark for ever|s/^\tt->dark = (uint16_t)(t->dark \& ~bit);/\t(void)0;/
a lost dark finger is told|s/return !dark;/return dark || !dark;/
BROKEN
echo "double-tap: $n broken variants, every one failed"
