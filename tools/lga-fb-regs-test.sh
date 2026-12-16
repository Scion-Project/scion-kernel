# SPDX-License-Identifier: MIT-0
# Run the Pixel 10 DPU register decoder under address and undefined-behaviour sanitizers.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -O1 -g -Wall -Wextra -Werror -pedantic \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    tools/lga_fb_regs_test.c -o "$tmp/lga_fb_regs_test"
"$tmp/lga_fb_regs_test"
