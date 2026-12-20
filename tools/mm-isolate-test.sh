#!/bin/sh
# SPDX-License-Identifier: MIT
# mali-metal's mm_isolate (mali-metal/mmtest/isolate.c: one kernel in a process of its own, for mm-pipelines'
# MM_PIPELINES_ISOLATE=1): mali-metal/tests/isolate_test.c under ASan/UBSan, then broken copies of isolate.c must each
# fail (or hang and be cut).
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
c=mali-metal/mmtest/isolate.c
# the children abort and fault on purpose: the sanitizers must let the signal through
export ASAN_OPTIONS=handle_segv=0:handle_abort=0
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	mali-metal/tests/isolate_test.c "$c" -o "$tmp/t"
"$tmp/t" > "$tmp/out"
cat "$tmp/out"
[ "$(grep -c 'isolate_test: one line' "$tmp/out")" = 1 ] || { echo "mm-isolate-test: a line buffered before the fork came out twice"; exit 1; }
mkdir -p "$tmp/mali-metal/mmtest" "$tmp/mali-metal/tests"
cp mali-metal/mmtest/isolate.h "$tmp/mali-metal/mmtest/"
cp mali-metal/tests/isolate_test.c "$tmp/mali-metal/tests/"
# a time limit macOS has too (it has no timeout(1)): the alarm outlives the exec
cut_at() { perl -e 'alarm shift; exec @ARGV or die "cut_at: $ARGV[0]: $!\n"' "$@"; }
cut_at 5 true || { echo "mm-isolate-test: cut_at does not run a command"; exit 1; }
if (cut_at 1 sleep 5) 2>/dev/null; then echo "mm-isolate-test: cut_at does not cut"; exit 1; fi
n=0
broken() {
	n=$((n + 1))
	sed "$1" "$c" > "$tmp/$c"
	if cmp -s "$c" "$tmp/$c"; then echo "mm-isolate-test: broken copy $n ($2) did not change isolate.c"; exit 1; fi
	cc -std=gnu11 -O1 -w -include stdlib.h "$tmp/mali-metal/tests/isolate_test.c" "$tmp/$c" -o "$tmp/b$n"
	if cut_at 30 "$tmp/b$n" > "$tmp/b$n.out" 2>&1 && [ "$(grep -c 'isolate_test: one line' "$tmp/b$n.out")" = 1 ]; then
		echo "mm-isolate-test: broken copy $n ($2) passed"; exit 1
	fi
	echo "mm-isolate-test: broken copy $n fails as it should: $2"
}
broken 's/if (WIFEXITED(status) \&\& WEXITSTATUS(status) == ISOLATE_MADE)/if (WIFEXITED(status) || 1)/' "a death counted as made"
broken 's/"Assertion failed", //' "the assertion line not looked for"
broken 's/      alarm(seconds);/      (void)seconds;/' "no time limit: a hung compiler hangs the run"
broken 's/#define ISOLATE_NOT  10 /#define ISOLATE_NOT  1 /' "a sanitizer's exit 1 taken for a refusal"
broken 's/   fflush(stdout);//; s/   _exit(r == 0/   exit(r == 0/' "the parent's buffered output written again by the child"
broken 's/const size_t take = (size_t)n < ISOLATE_KEEP - have ? (size_t)n : ISOLATE_KEEP - have;/const size_t take = (size_t)n;/' "the child's output past 4 KB written past the buffer"
echo "mm-isolate-test: all good"
