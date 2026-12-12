#!/bin/sh
# SPDX-License-Identifier: MIT-0
# How lx_pci.c's thread spaces its looks at the Wi-Fi chip's interrupt when the link is quiet
# (wifi/lx/brcmfmac/lx_poll_backoff.h) on this machine: tools/lx_poll_backoff_test.c built against it under the address and
# undefined-behaviour sanitizers, and run. The header is plain C.
# usage: tools/lx-poll-backoff-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I wifi/lx/brcmfmac \
    tools/lx_poll_backoff_test.c -o "$tmp/lx_poll_backoff_test"
"$tmp/lx_poll_backoff_test"
