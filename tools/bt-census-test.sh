#!/bin/sh
# SPDX-License-Identifier: MIT-0
# drivers/bluetooth/bcm4361/hakios.bt_census.h, the count-only census of what passes between iOS's bluetoothd and the
# Galaxy S9's BCM4361 (bt_census=N), with tools/bt_census_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. The header is plain C.
# usage: tools/bt-census-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/bt_census_test.c -o "$tmp/bt_census_test"
"$tmp/bt_census_test"
