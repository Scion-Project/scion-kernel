#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The lock every Exynos GPIO register write goes through (drivers/soc/exynos/hakios.exynos_gpio_rmw.h, the rule of
# hakios.exynos_gpio.c) on this machine: tools/exynos_gpio_test.c built against it under the address and
# undefined-behaviour sanitizers and run with concurrent writers of simulated banks; then the eight deliberately wrong
# rules, each of which must fail. Wrong rule 1 is the private helper the drivers had (read, change, write, no lock).
# Rules 1-3 are built into the test (GPIO_BREAK); 4-8 are the header itself with one line changed.
# usage: tools/exynos-gpio-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
hdr=drivers/soc/exynos/hakios.exynos_gpio_rmw.h
CF="-O1 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -fno-sanitize-recover=all"
# shellcheck disable=SC2086
cc $CF -DGPIO_BREAK=0 -DRMW_HEADER="\"$PWD/$hdr\"" tools/exynos_gpio_test.c -o "$tmp/exynos_gpio_test"
"$tmp/exynos_gpio_test"

# the header with one line changed: "N|perl expression" (perl, not sed: GNU and BSD sed differ on \t, \n and -i);
# each must change the file
mutate() {
    perl -0777 -pe "$2" "$hdr" > "$tmp/rmw$1.h"
    if cmp -s "$hdr" "$tmp/rmw$1.h"; then
        echo "exynos-gpio-test: wrong rule $1 changed nothing in $hdr: the test's expression is stale"
        exit 1
    fi
}
# 4: out() gives the lock back before the function is written; its helper writes the function from a word read before
# the lock was given back
mutate 4 's/(^exynos_gpio_rmw_out(?:(?!^\}).)*?EXYNOS_GPIO_RMW_DAT[^\n]*\n)[^\n]*\n/$1\tEXYNOS_GPIO_UNLOCK(bank);\n\texynos_gpio_rmw_stale(bank, pin);\n\treturn;\n/ms;
 s{^/\* a pin an output at a level: the level, then the function, in one hold of the lock \*/$}{static inline void exynos_gpio_rmw_stale(EXYNOS_GPIO_BANK *bank, unsigned pin) { uint32_t con = EXYNOS_GPIO_RD(bank, 0); if (((con >> (4 * pin)) & 0xfu) != 1u) { EXYNOS_GPIO_WR(bank, 0, (con & ~(0xfu << (4 * pin))) | (1u << (4 * pin))); } }}m'
mutate 5 's/^\tif \(want != old\) \{$/\tif (1) {/mg'
mutate 6 's/\(old & ~mask\) \| \(value & mask\)/(old & ~mask) | value/g'
mutate 7 '1 while s/(^exynos_gpio_rmw_pull(?:(?!^\}).)*?)EXYNOS_GPIO_RMW_PUD/$1EXYNOS_GPIO_RMW_CON/ms'
mutate 8 's/(^exynos_gpio_rmw_drive\((?:(?!^\}).)*?)uint32_t field = \(1u << width\) - 1;/$1uint32_t field = 0xfu; width = 4;/ms'

for n in 1 2 3 4 5 6 7 8; do
    h="$PWD/$hdr"
    b=$n
    if [ "$n" -ge 4 ]; then
        h="$tmp/rmw$n.h"
        b=0
    fi
    # shellcheck disable=SC2086
    cc $CF -DGPIO_BREAK=$b -DRMW_HEADER="\"$h\"" tools/exynos_gpio_test.c -o "$tmp/broken$n"
    if timeout 60 "$tmp/broken$n" > "$tmp/out$n" 2>&1; then
        echo "exynos-gpio-test: the wrong rule $n passed: the test does not see it"
        exit 1
    fi
    echo "wrong rule $n: caught ($(grep -c '^FAIL' "$tmp/out$n") failures shown, $(grep -c 'a change was lost\|relit the flashlight\|back into reset' "$tmp/out$n") of them lost changes; $(grep '^FAIL' "$tmp/out$n" | head -1 | cut -c1-200))"
done
echo "exynos-gpio-test: ok"
