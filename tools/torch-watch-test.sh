#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The flashlight's pin watch (the iOS 27 fork's bsd/sys/hakios.torch_watch.h: its bsd/dev/starlte_torch.c reads the LED's
# pins back after every off-write, looks at them at every wake and never sleeps longer than the torch's own limit) on this
# machine: tools/torch_watch_test.c built against the header under the address and undefined-behaviour sanitizers and
# run; then the header with one line changed, six ways, each of which must fail. Wrong rule 1 is the driver as it was:
# the off-write trusted, no look, an hour's sleep.
# usage: tools/torch-watch-test.sh [HEADER]   (default: the pinned fork's, through tools/xnu-tree.py)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
hdr=${1:-$(python3 tools/xnu-tree.py added ios-27)/bsd/sys/hakios.torch_watch.h}
if [ ! -f "$hdr" ]; then
    echo "torch-watch-test: $hdr is not there: the pinned fork has no pin watch yet"
    exit 1
fi
hdr=$(cd "$(dirname "$hdr")" && pwd)/$(basename "$hdr")
CF="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
# shellcheck disable=SC2086
cc $CF -DWATCH_HEADER="\"$hdr\"" tools/torch_watch_test.c -o "$tmp/torch_watch_test"
"$tmp/torch_watch_test"

# the header with one line changed: each must change the file, build, and fail the test
wrong() {
    n=$1
    what=$2
    shift 2
    sed "$@" "$hdr" > "$tmp/watch$n.h"
    if cmp -s "$hdr" "$tmp/watch$n.h"; then
        echo "torch-watch-test: wrong rule $n changed nothing in $hdr: the test's sed is stale"
        exit 1
    fi
    # shellcheck disable=SC2086
    cc $CF -Wno-unused-function -DWATCH_HEADER="\"$tmp/watch$n.h\"" tools/torch_watch_test.c -o "$tmp/torch_watch_test$n"
    if timeout 60 "$tmp/torch_watch_test$n" > "$tmp/out$n" 2>&1; then
        echo "torch-watch-test: wrong rule $n ($what) PASSED: the test does not see it"
        exit 1
    fi
    echo "torch-watch-test: wrong rule $n ($what) is caught: $(grep -c '^FAIL' "$tmp/out$n") failure(s), the first: $(grep -m1 '^FAIL' "$tmp/out$n" | cut -c1-150)"
}
# 1: the driver as it was: the off-write trusted (no read back), no look at a wake, an hour's sleep while dark
wrong 1 "the old driver: off-write trusted, no look, an hour's sleep" \
    -e '/^torch_watch_lower/,/^}/s/^\t\tif (low) {$/\t\tif (low || true) {/' \
    -e '/^torch_watch_look/,/^}/s/^\tif (high == 0) {$/\tif (high == 0 || true) {/' \
    -e '/^torch_watch_sleep_s/,/^}/s/^\treturn limit_s;$/\treturn 3600;/'
# 2: the off-write not read back
wrong 2 "the off-write not read back" -e '/^torch_watch_lower/,/^}/s/^\t\tif (low) {$/\t\tif (low || true) {/'
# 3: an hour's sleep while dark
wrong 3 "an hour's sleep while dark" -e '/^torch_watch_sleep_s/,/^}/s/^\treturn limit_s;$/\treturn 3600;/'
# 4: the look does not see the torch's pin while dark
wrong 4 "the look blind to the torch's pin" \
    -e '/^torch_watch_look/,/^}/s/^\tunsigned must = lit ? 1u << TORCH_WATCH_FLASH : (1u << TORCH_WATCH_TORCH) | (1u << TORCH_WATCH_FLASH);$/\tunsigned must = 1u << TORCH_WATCH_FLASH; (void)lit;/'
# 5: the look puts the torch out while the driver holds it lit
wrong 5 "the look lowers the torch's pin while lit" \
    -e '/^torch_watch_look/,/^}/s/^\tunsigned must = lit ? 1u << TORCH_WATCH_FLASH : (1u << TORCH_WATCH_TORCH) | (1u << TORCH_WATCH_FLASH);$/\tunsigned must = (1u << TORCH_WATCH_TORCH) | (1u << TORCH_WATCH_FLASH); (void)lit;/'
# 6: no quick looks after the off-write: straight to the long sleep
wrong 6 "no quick looks after an off-write" \
    -e '/^torch_watch_sleep_s/,/^}/s/^\tif (lit || looks < TORCH_WATCH_SETTLE || limit_s == 0) {$/\tif (lit || looks > 1000000u || limit_s == 0) {/'
echo "torch-watch-test: ok, and the six wrong rules are caught"
