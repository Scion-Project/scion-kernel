#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's sensor hub told whether the screen is on (drivers/input/ssp/sensors/hakios.ssp_lcd.h, hakios.ssp.c goes
# through it) on this machine: tools/ssp_lcd_test.c built against it under the address and undefined-behaviour sanitizers,
# and run. Then the same test against copies of the header each with one rule broken on purpose: every one must fail.
# usage: tools/ssp-lcd-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/ssp_lcd_test.c -o "$tmp/ssp_lcd_test"
"$tmp/ssp_lcd_test"

# broken on purpose: name|sed expression on the header
h=drivers/input/ssp/sensors/hakios.ssp_lcd.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/ssp_lcd_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "ssp-lcd: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/ssp_lcd_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "ssp-lcd: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
SLEEP with no settle time|s/if (screen_off \&\& off_for_ms < SLCD_SETTLE_MS) {/if (screen_off \&\& off_for_ms < 1u) {/
WAKEUP waits for a settle time|s/want_off = screen_off;/want_off = screen_off; if (!screen_off \&\& s->told_off \&\& (now_ms % 3000u) != 0) { return 0; }/
SLEEP tried for ever|s/if (want_off \&\& s->tries >= SLCD_SLEEP_TRIES) {/if (want_off \&\& s->tries >= 1000u) {/
WAKEUP given up|s/if (want_off \&\& s->tries >= SLCD_SLEEP_TRIES) {/if (s->tries >= SLCD_SLEEP_TRIES) {/
no wait between tries|s/if (s->tries != 0 \&\& now_ms - s->tried_ms < SLCD_RETRY_MS) {/if (s->tries != 0 \&\& now_ms - s->tried_ms < 1u) {/
the wrong message for off|s/return want_off ? SLCD_MSG_SLEEP : SLCD_MSG_WAKEUP;/return want_off ? 0xD4u : SLCD_MSG_WAKEUP;/
a message not taken counts as taken|s/s->told_off = msg == SLCD_MSG_SLEEP;/s->told_off = msg == SLCD_MSG_SLEEP; } else if (msg == SLCD_MSG_SLEEP) { s->told_off = true;/
the off period may be shorter|s/return off_ms > cur_ms ? off_ms : cur_ms;/return off_ms;/
proximity slowed|s/|| (keep_mask \& (1u << id)) != 0) {/) { (void)keep_mask;/
BROKEN
echo "ssp-lcd: $n broken variants, each failed as it must"
