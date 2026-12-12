#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The link's quality as the kernel tells it to wifid (drivers/wifi/hakios.apple80211_lqm.h): the link and RSSI events
# as iOS 27 reads them, nothing made up when the noise floor is not measured, the events' size as kev_post_msg() counts
# it, and the status bar's bars for an RSSI; tools/apple80211_lqm_test.c built under the address and undefined-behaviour
# sanitizers, and run. Then the header compiles freestanding (it is a codec: no kernel, no C library beyond its headers).
# usage: tools/apple80211-lqm-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
	tools/apple80211_lqm_test.c -o "$tmp/apple80211_lqm_test"
"$tmp/apple80211_lqm_test"
printf '#include "hakios.apple80211_lqm.h"\nunsigned f(int r) { return hakios_lqm_bars_expected(r); }\n' > "$tmp/f.c"
${CC:-cc} -std=c11 -ffreestanding -Idrivers/wifi -Wall -Wextra -Werror -c "$tmp/f.c" -o "$tmp/f.o"
echo "apple80211-lqm-test: hakios.apple80211_lqm.h compiles freestanding"
