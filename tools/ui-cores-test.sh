#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which cores the scheduler is offered while the interface is in use (drivers/power/exynos/hakios.ui_cores.h, the fork's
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
h=drivers/power/exynos/hakios.ui_cores.h
mkdir -p "$tmp/drivers/power/exynos" "$tmp/tools"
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
	if "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "ui-cores: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
may leave the scheduler nothing|s/if ((base \& ~UICORES_CPU0) == 0) {/if (false) {/
no linger|s/now_ms - s->last_use_ms < UICORES_LINGER_MS/now_ms == s->last_use_ms/
linger never ends|s/now_ms - s->last_use_ms < UICORES_LINGER_MS/now_ms - s->last_use_ms <= UICORES_LINGER_MS/
drops before any use|s/drop = s->seen_use \&\& /drop = /
mode 0 drops too|s/\tdefault:\n\t\tdrop = false;/X/;s/\t\tdrop = false;/\t\tdrop = mode == 0;/
drops more than cpu0|s/return drop ? base \& ~UICORES_CPU0 : base;/return drop ? base \& ~0x3u : base;/
BROKEN
echo "ui-cores: $n broken variants, each failed as it must"
