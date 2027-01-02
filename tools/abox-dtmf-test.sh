#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The keypad's tone in a call (drivers/audio/abox/hakios.abox_dtmf.h) on this machine: each key's two frequencies, its level, no
# overflow, and silence left as it was.
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I drivers/audio/abox tools/abox_dtmf_test.c -o "$tmp/t" -lm
"$tmp/t"
