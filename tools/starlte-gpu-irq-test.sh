#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Host test of drivers/gpu/mali/hakios.starlte_gpu_irq.h under ASan and UBSan.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/starlte_gpu_irq_test.c -o "$tmp/starlte_gpu_irq_test"
"$tmp/starlte_gpu_irq_test"
