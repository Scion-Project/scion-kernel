#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9 keys driver's press after a key woke the phone from a system sleep (drivers/input/hakios.exynos_keys_wake.h)
# under ASan/UBSan; then broken copies of the header must each fail.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
h=drivers/input/hakios.exynos_keys_wake.h
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/exynos_keys_wake_test.c -o "$tmp/t"
"$tmp/t"
# sws_wake_reason numbering: the header's numbers must be the sleep driver's
hw=drivers/power/exynos/hakios.sweet_suspend_hw.h
awk '/^enum sws_wake_reason/{f=1;n=0;next} f&&/SWS_WAKE_COUNT/{exit} f&&/SWS_WAKE_/{sub(/[ ,=].*/,"");gsub(/[\t ]/,"");print n" "$0;n++}' "$hw" > "$tmp/enum"
grep -qx "1 SWS_WAKE_POWER_KEY" "$tmp/enum" && grep -qx "2 SWS_WAKE_BIXBY_KEY" "$tmp/enum" || {
	echo "exynos-keys-wake-test: the wake numbers do not match enum sws_wake_reason"; cat "$tmp/enum"; exit 1; }
mkdir -p "$tmp/drivers/input" "$tmp/tools"
cp tools/exynos_keys_wake_test.c "$tmp/tools/"
n=0
broken() {
	n=$((n + 1))
	sed "$1" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then echo "exynos-keys-wake-test: broken copy $n ($2) did not change the header"; exit 1; fi
	cc -O1 -w "$tmp/tools/exynos_keys_wake_test.c" -o "$tmp/b$n"
	if "$tmp/b$n" >/dev/null 2>&1; then echo "exynos-keys-wake-test: broken copy $n ($2) passed"; exit 1; fi
	echo "exynos-keys-wake-test: broken copy $n fails as it should: $2"
}
broken 's/return usable \&\& live \&\& !held_now \&\& !reported_held;/return usable \&\& live \&\& !reported_held;/' "posted while the key is still held (twice)"
broken 's/return usable \&\& live \&\& !held_now \&\& !reported_held;/return usable \&\& live \&\& !held_now;/' "posted although already reported"
broken 's/return usable \&\& live \&\& !held_now/return usable \&\& !held_now/' "a key held since boot believed"
broken 's/woke == KEYS_WAKE_NONE || woke != which/woke == KEYS_WAKE_NONE/' "any key wake posts every key"
broken 's/#define KEYS_WAKE_BIXBY         2u/#define KEYS_WAKE_BIXBY         3u/' "Bixby's number off by one"
echo "exynos-keys-wake-test: all good"
