#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The storage driver's write filter (drivers/storage/ufs/guard/hakios.ufs_wfilter.h: which writes drivers/storage/ufs/disk/hakios.ufs.c
# lets through to the flash, and which partition may take them) on this machine: tools/ufs_wfilter_test.c built against
# it under the address and undefined-behaviour sanitizers, and run: a Galaxy S9's partition table, hostile writes and
# tables, and the decisions of before compared with today's over a sweep. The header is plain C.
# usage: tools/ufs-write-filter-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	tools/ufs_wfilter_test.c -o "$tmp/ufs_wfilter_test"
"$tmp/ufs_wfilter_test"
