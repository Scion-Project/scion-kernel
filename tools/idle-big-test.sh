#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's big cores while nobody uses the phone (drivers/power/exynos/cpufreq/hakios.idle_big.h, the fork's governor goes
# through it) on this machine: tools/idle_big_test.c built against it under the address and undefined-behaviour sanitizers,
# and run. Then the same test against copies of the header each with one rule broken on purpose: every one must fail.
# usage: tools/idle-big-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/idle_big_test.c -o "$tmp/idle_big_test"
"$tmp/idle_big_test"

# broken on purpose: name|sed expression on the header
h=drivers/power/exynos/cpufreq/hakios.idle_big.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/idle_big_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "idle-big: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/idle_big_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "idle-big: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
the way back waits for the dwell|s/if (!idle || s->over >= IBIG_OVER_LOOKS) {/if ((!idle \&\& l->now_ms - s->changed_ms >= IBIG_REPARK_MS) || s->over >= IBIG_OVER_LOOKS) {/
parks with the screen on|s/bool idle = l->enabled != 0 \&\& l->screen_off \&\&/bool idle = l->enabled != 0 \&\&/
parks at the first quiet look|s/if (s->fit >= IBIG_FIT_LOOKS \&\&/if (s->fit >= 1 \&\&/
parks again at once|s/l->now_ms - s->changed_ms >= IBIG_REPARK_MS)) {/l->now_ms - s->changed_ms >= 1)) {/
the idle floor ignores a finger|s/if (idle_khz == 0 || in_use) {/if (idle_khz == 0 || (in_use \&\& false)) {/
the idle floor may raise the floor|s/return want < floor_khz ? want : floor_khz;/return want;/
a slower start per core than measured|s/#define IBIG_GIVE_US            300u/#define IBIG_GIVE_US            400u/
BROKEN
echo "idle-big: $n broken variants, each failed as it must"
