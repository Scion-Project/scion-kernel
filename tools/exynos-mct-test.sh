#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Exynos 9810's multi-core timer (drivers/power/exynos/suspend/hakios.exynos_mct.h, the fork's starlte_mct.c goes
# through it) on this machine: tools/exynos_mct_test.c built against it under the address and undefined-behaviour sanitizers,
# and run. Then the same test against copies of the header each with one rule broken on purpose: every one must fail.
# usage: tools/exynos-mct-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags="-O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
cc $flags tools/exynos_mct_test.c -o "$tmp/exynos_mct_test"
"$tmp/exynos_mct_test"

# broken on purpose: name|sed expression on the header
h=drivers/power/exynos/suspend/hakios.exynos_mct.h
mkdir -p "$tmp/$(dirname "$h")" "$tmp/tools"
cp tools/exynos_mct_test.c "$tmp/tools/"
n=0
while IFS='|' read -r name expr; do
	[ -n "$name" ] || continue
	sed "$expr" "$h" > "$tmp/$h"
	if cmp -s "$h" "$tmp/$h"; then
		echo "exynos-mct: the broken variant '$name' changed nothing" >&2
		exit 1
	fi
	cc $flags "$tmp/tools/exynos_mct_test.c" -o "$tmp/broken"
	if timeout 60 "$tmp/broken" > "$tmp/out" 2>&1; then
		echo "exynos-mct: the broken variant '$name' passed" >&2
		exit 1
	fi
	n=$((n + 1))
done <<'BROKEN'
a carried low word accepted|s/if (hi_before != hi_after) {/if (hi_before > hi_after) {/
the divider ignored|s/return (src_hz \/ psc) >> div;/(void)div; return src_hz \/ psc;/
the rate check one-sided|s/return expect_hz != 0 \&\& rate_hz + slack >= expect_hz \&\& rate_hz <= (uint64_t)expect_hz + slack;/return expect_hz != 0 \&\& rate_hz + slack >= expect_hz;/
the comparator value wraps|s/return now > UINT64_MAX - add ? UINT64_MAX : now + add;/return now + add;/
arming sets auto-reload|s/return (tcon | MCT_G_TCON_START | MCT_G_TCON_COMP_EN(comp)) \& ~MCT_G_TCON_COMP_AUTO(comp);/return tcon | MCT_G_TCON_START | MCT_G_TCON_COMP_EN(comp) | MCT_G_TCON_COMP_AUTO(comp);/
arming clears the other comparators|s/return (tcon | MCT_G_TCON_START | MCT_G_TCON_COMP_EN(comp)) \& ~MCT_G_TCON_COMP_AUTO(comp);/return (tcon \& MCT_G_TCON_START) | MCT_G_TCON_START | MCT_G_TCON_COMP_EN(comp);/
disarming puts START back as it was before the test (the first rule: it can stop the counter)|s/return (tcon_now \& ~mine) | (tcon_before \& mine);/return (tcon_now \& ~mine \& ~MCT_G_TCON_START) | (tcon_before \& (mine | MCT_G_TCON_START));/
disarming always stops the counter|s/return (tcon_now \& ~mine) | (tcon_before \& mine);/return (tcon_now \& ~mine \& ~MCT_G_TCON_START) | (tcon_before \& mine);/
disarming starts a stopped counter|s/return (tcon_now \& ~mine) | (tcon_before \& mine);/return (tcon_now \& ~mine) | (tcon_before \& mine) | MCT_G_TCON_START;/
disarming leaves the comparator enabled|s/return (tcon_now \& ~mine) | (tcon_before \& mine);/return tcon_now | (tcon_before \& mine);/
no flag always reads as a dead comparator (the first test: one cause for two)|s/return count_after >= comp_written ? MCT_MATCH_PASSED_NO_FLAG : MCT_MATCH_NOT_REACHED;/(void)count_after; return MCT_MATCH_NOT_REACHED;/
the counter not looked at after the wait|s/return count_after >= comp_written ? MCT_MATCH_PASSED_NO_FLAG : MCT_MATCH_NOT_REACHED;/(void)count_after; return MCT_MATCH_PASSED_NO_FLAG;/
the value read back not compared|s/if (comp_read != comp_written || (tcon_read/if (comp_read > UINT64_MAX - 1 || (tcon_read/
only the low word of the value compared|s/if (comp_read != comp_written || (tcon_read/if ((uint32_t)comp_read != (uint32_t)comp_written || (tcon_read/
the enable read back not looked at|s/ || (tcon_read \& MCT_G_TCON_COMP_EN(comp)) == 0 || / || comp > 1000u || /
any comparator's enable counts as this one's|s/ || (tcon_read \& MCT_G_TCON_COMP_EN(comp)) == 0 || / || comp > 1000u || (tcon_read \& 0xffu) == 0 || /
a counter not started counts as armed|s/ || (tcon_read \& MCT_G_TCON_START) == 0) {/) {/
a flag overruled by what was read back|s/^	if (flag) {$/	if (flag \&\& comp_read == comp_written) {/
two verdicts read the same|s/"NO match and the counter has not reached the value: the counter, not the comparator"/"NO match: the comparator did not read back as armed (the writes did not land there)"/
a comparator with its interrupt on counts as free|s/ \&\& (int_enb \& (1u << comp)) == 0;/; (void)int_enb;/
the wrong comparator registers|s/#define MCT_G_COMP_L(i)         (0x200u + 0x10u \* (i))/#define MCT_G_COMP_L(i)         (0x200u + 0x8u * (i))/
BROKEN
echo "exynos-mct: $n broken variants, each failed as it must"
