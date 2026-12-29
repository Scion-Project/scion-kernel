#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Quieter diagnostics while the screen is off (drivers/power/exynos/suspend/hakios.quiet_diag.h, the fork's log thread and governor go
# through it) on this machine: tools/quiet_diag_test.c built against it under the address and undefined-behaviour sanitizers,
# and run. Then the same test against copies of the header each with one rule broken on purpose: every one must fail.
# usage: tools/quiet-diag-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/quiet_diag_test.c -o "$tmp/quiet_diag_test"
"$tmp/quiet_diag_test"

# broken on purpose: name|sed expression on the header
h=drivers/power/exynos/suspend/hakios.quiet_diag.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/quiet_diag_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "quiet-diag: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/quiet_diag_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "quiet-diag: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
no write when the ring fills|s/return waiting >= ring_size \/ QDIAG_LOG_RING_PART;/(void)waiting; (void)ring_size; return false;/
the period not capped|s/if (off_s > QDIAG_LOG_OFF_S_MOST) {/if (off_s > 100000000u) {/
quiet with the screen on|s/if (off_s == 0 || !screen_off || off_for_ms < QDIAG_SETTLE_MS) {/if (off_s == 0 || (!screen_off \&\& false) || off_for_ms < QDIAG_SETTLE_MS) {/
quiet at once|s/if (off_s == 0 || !screen_off || off_for_ms < QDIAG_SETTLE_MS) {/if (off_s == 0 || !screen_off || off_for_ms < 1u) {/
a write one tick late|s/if (since_write_s >= off_s) {/if (since_write_s > off_s) {/
the governor may speak more often|s/return off_s > base_s ? off_s : base_s;/return off_s;/
the governor speaks where it was silent|s/if (base_s == 0 || off_s == 0 || !screen_off || off_for_ms < QDIAG_SETTLE_MS) {/if (off_s == 0 || !screen_off || off_for_ms < QDIAG_SETTLE_MS) {/
BROKEN
echo "quiet-diag: $n broken variants, each failed as it must"
