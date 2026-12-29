#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The A55s' floor while the screen animates (drivers/power/exynos/cpufreq/hakios.anim_floor.h; the fork's governor goes through it)
# on this machine: tools/anim_floor_test.c built against it under the address and undefined-behaviour sanitizers, and run;
# then the seven deliberately wrong rules (ANIM_FLOOR_BREAK=1..7), each of which must fail. The header is plain C.
# usage: tools/anim-floor-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
CF="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
# shellcheck disable=SC2086
cc $CF -DANIM_FLOOR_BREAK=0 tools/anim_floor_test.c -o "$tmp/anim_floor_test"
"$tmp/anim_floor_test"
for n in 1 2 3 4 5 6 7; do
    # shellcheck disable=SC2086
    cc $CF -DANIM_FLOOR_BREAK=$n tools/anim_floor_test.c -o "$tmp/broken$n"
    if timeout 60 "$tmp/broken$n" > "$tmp/out$n" 2>&1; then
        echo "anim-floor-test: the wrong rule $n passed: the test does not see it"
        exit 1
    fi
    echo "wrong rule $n: caught ($(grep -c '^FAIL' "$tmp/out$n") of the first 40 failures shown, $(tail -1 "$tmp/out$n"))"
done
echo "anim-floor-test: ok"
