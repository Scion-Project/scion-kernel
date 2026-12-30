#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9 panel's state read back (drivers/display/panel/s6e3ha8/hakios.s6e3ha8_state.h, kern.hakios.panel_state) on this
# machine: tools/s6e3ha8_state_test.c under the address and undefined-behaviour sanitizers, then the four broken
# variants (HA8_STATE_MUTATION=1..4), each of which must fail. Plain C: nothing of the kernel.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/s6e3ha8_state_test.c \
	-o "$tmp/t0"
"$tmp/t0"
for m in 1 2 3 4; do
	cc -O1 -Wall -Wextra -DHA8_STATE_MUTATION=$m tools/s6e3ha8_state_test.c -o "$tmp/t$m"
	if timeout 60 "$tmp/t$m" > "$tmp/out$m"; then
		echo "broken variant $m NOT caught"; exit 1
	fi
	echo "broken variant $m caught: $(tail -1 "$tmp/out$m")"
done
echo "s6e3ha8-state-test: OK"
