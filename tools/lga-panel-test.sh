#!/bin/sh
# SPDX-License-Identifier: MIT-0
# drivers/display/panel/lga/hakios.lga_panel.h and hakios.gs_panels.h, the Pixel 10 panel driver's arithmetic and table, with
# tools/lga_panel_test.c built against them under the address and undefined-behaviour sanitizers, and run. Plain C.
# usage: tools/lga-panel-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all tools/lga_panel_test.c -o "$tmp/lga_panel_test"
"$tmp/lga_panel_test"
