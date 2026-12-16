#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Galaxy S9's flashlight rules (drivers/camera/exynos/hakios.s2mpb02_flash.h: the iOS 27 fork's bsd/dev/starlte_torch.c,
# torch=1) on this machine: tools/s2mpb02_flash_test.c built against them under the address and undefined-behaviour
# sanitizers, and run. Among other things it proves that no S2MPB02 register but the flash block's torch bits (never the
# cameras' supplies, the flash current or a torch above 60 mA) can be written.
# usage: tools/s2mpb02-flash-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/s2mpb02_flash_test.c \
    -o "$tmp/s2mpb02_flash_test"
"$tmp/s2mpb02_flash_test"
