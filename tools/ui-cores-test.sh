#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which cores the scheduler is offered while the interface is in use (drivers/power/exynos/cpufreq/hakios.ui_cores.h, the fork's
# governor goes through it) on this machine: tools/ui_cores_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. Then the same test against copies of the header each with one rule broken on
# purpose: every one must fail.
# usage: tools/ui-cores-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/ui_cores_test.c -o "$tmp/ui_cores_test"
"$tmp/ui_cores_test"

# broken on purpose: name|sed expression on the header
h=drivers/power/exynos/cpufreq/hakios.ui_cores.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/ui_cores_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "ui-cores: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/ui_cores_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "ui-cores: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
may leave the scheduler nothing|s/if ((base \& ~UICORES_CPU0) == 0) {/if (false) {/
no linger|s/now_ms - s->last_use_ms < UICORES_LINGER_MS/now_ms == s->last_use_ms/
linger never ends|s/now_ms - s->last_use_ms < UICORES_LINGER_MS/now_ms - s->last_use_ms <= UICORES_LINGER_MS/
drops before any use|s/moving = s->seen_use \&\& /moving = /
mode 0 drops too|s/\t\tdrop = false;/\t\tdrop = mode == 0;/
drops more than cpu0|s/return drop ? base \& ~UICORES_CPU0 : base;/return drop ? base \& ~0x3u : base;/
mode 1 follows the lock|s/\t\tdrop = moving;/\t\tdrop = moving \&\& !uicores_transition(now_ms, s);/
mode 3 without a finger|s/drop = moving \&\& uicores_driven(now_ms, s) \&\& /drop = moving \&\& /
mode 3 without frames|s/drop = moving \&\& uicores_driven/drop = uicores_driven/
the touch window never ends|s/uicores_within(now_ms, s->touch_ms, UICORES_TOUCH_MS)/uicores_within(now_ms, s->touch_ms, UINT32_MAX)/
a touch after the look is missed|s/return now_ms < at || /return /
a touch from before the wake counts|s/(!s->seen_on || s->touch_ms >= s->on_ms)/true/
the wake is never seen|s/s->was_off = s->display_off;/s->was_off = false;/
a press changes nothing|s/(s->seen_press \&\& uicores_within/(false \&\& uicores_within/
the display off changes nothing|s/return s->display_off || /return /
mode 3 ignores the lock|s/ \&\& !uicores_transition(now_ms, s);/;/
the press window as long as the linger|s/#define UICORES_PRESS_MS        3000u/#define UICORES_PRESS_MS        500u/
the touch window off by one|s/return now_ms < at || now_ms - at < span;/return now_ms < at || now_ms - at <= span;/
BROKEN
echo "ui-cores: $n broken variants, each failed as it must"
