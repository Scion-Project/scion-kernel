#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The stepped drivers' switch (drivers/core/hakios.bringup_arg.h: mali=on, shub=on, s6sy761=1, their _stop=N, and the old
# numbers mali=9, shub=6 still taken) on this machine: tools/bringup_arg_test.c built against it under the address and
# undefined-behaviour sanitizers, and run; then broken copies of the header, each of which must fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/bringup_arg_test.c -o "$tmp/bringup_arg_test"
"$tmp/bringup_arg_test"

h=drivers/core/hakios.bringup_arg.h
mkdir -p "$tmp/drivers/core" "$tmp/tools"
cp tools/bringup_arg_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "bringup-arg: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/bringup_arg_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "bringup-arg: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
an absent argument is on|s/^\t\treturn 0;$/\t\treturn top;/
the old top number not on|s/} else if (n >= top) {/} else if (n > top) {/
the old numbers not capped|s/^\t\tn = top;$/\t\tn += 0;/
the stop may add steps|s/if (stop != 0 \&\& stop < n) {/if (stop != 0) {/
a stop of 0 stops everything|s/if (stop != 0 \&\& stop < n) {/if (stop < n) {/
the old number 0 is on|s/} else if (n == 0) {/} else if (n == top + 1) {/
a word's prefix is the word|s/return \*word == 0 \&\& \*text == 0;/return *word == 0;/
a number with letters after it is a number|s/^\t\t\treturn false;$/\t\t\tbreak;/
the old stops not marked deprecated|s/^\t\t\*deprecated = true;$/\t\t*deprecated = false;/
BROKEN
echo "bringup-arg: all passed ($n broken variants failed)"
