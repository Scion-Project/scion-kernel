#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Exynos 9810 TMU's register map and calibration arithmetic (drivers/power/exynos/thermal/hakios.exynos_tmu.h, what
# drivers/power/exynos/thermal/hakios.exynos_tmu.c reads the Galaxy S9's temperatures with) on this machine: tools/exynos_tmu_test.c
# built against it under the address and undefined-behaviour sanitizers, and run. The header is plain C.
# usage: tools/exynos-tmu-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# (the header takes the SoC's addresses from sys/hakios.exynos_soc.h, which the build makes from the SoC chosen: the 9810's here)
mkdir -p "$tmp/sys"
printf '#include "hakios.exynos9810_soc.h"\n' > "$tmp/sys/hakios.exynos_soc.h"
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I"$tmp" -Isocs/exynos9810/include tools/exynos_tmu_test.c -o "$tmp/exynos_tmu_test"
"$tmp/exynos_tmu_test"
