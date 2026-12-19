#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Host test of drivers/display/sweetfb/hakios.sweetfb_dpp_retry.h under ASan and UBSan.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all tools/sweetfb_dpp_retry_test.c -o "$tmp/sweetfb_dpp_retry_test"
"$tmp/sweetfb_dpp_retry_test"
