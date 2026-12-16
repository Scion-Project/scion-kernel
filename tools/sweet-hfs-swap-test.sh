#!/bin/sh
# SPDX-License-Identifier: MIT-0
# renamex_np(RENAME_SWAP) on the HFS+ root (drivers/storage/hfs/hakios.sweet_hfs_swap.h, which the ios-27 kernel's
# bsd/sweet_hfs/core/hfs_vnops.c takes through profiles/ios-27.copy) on this machine: tools/sweet_hfs_swap_test.c runs the
# checks and the three catalog moves against a model catalog with every move and every undo made to fail in turn, under
# the address and undefined-behaviour sanitizers. The header is plain C.
# usage: tools/sweet-hfs-swap-test.sh [seeds]
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweet_hfs_swap_test.c -o "$tmp/sweet_hfs_swap_test"
"$tmp/sweet_hfs_swap_test" "${1:-400}"
