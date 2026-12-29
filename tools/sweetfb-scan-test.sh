#!/bin/sh
# SPDX-License-Identifier: MIT-0
# Which of iOS's swaps the display controller could read by itself, and a copy that leaves out the rows a buffer already
# holds (drivers/display/sweetfb/hakios.sweetfb_scan.h) on this machine: tools/sweetfb_scan_test.c built against it under
# the address and undefined-behaviour sanitizers. Then the same test against copies of the header with one mistake in each:
# every one has to fail, or the test would not have caught that mistake.
# usage: tools/sweetfb-scan-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/sweetfb_scan_test.c -o "$2"
}
build drivers/display/sweetfb "$tmp/sweetfb_scan_test"
# (the fork includes it from C++)
echo '#include "hakios.sweetfb_scan.h"' | c++ -x c++ -std=c++17 -Wall -Wextra -Werror -Wno-unused-function -fsyntax-only -I drivers/display/sweetfb -
"$tmp/sweetfb_scan_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/display/sweetfb/hakios.sweetfb_scan.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("sweetfb-scan-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "sweetfb-scan-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -rf "$tmp/m$n"
	echo "sweetfb-scan-test: caught: $4"
}
S=hakios.sweetfb_scan.h
mistake $S 'rec += second != 0 && first == 0 ? 0x48 : 0;' 'rec += second != 0 ? 0x48 : 0;' 'the record taken for the longer one'
mistake $S 'rec += second != 0 && first == 0 ? 0x48 : 0;' '(void)first; (void)second;' 'the longer record not known'
mistake $S 'if ((mask & (1u << i)) == 0 || n == 0) {' 'if (n == 0) {' 'a layer that is off counted'
mistake $S 'if ((mask & (1u << i)) == 0 || n == 0) {' 'if ((mask & (1u << i)) == 0) {' 'a layer without a surface counted'
mistake $S '		if (++found > 1) {' '		if (++found > 2) {' 'two layers taken for one'
mistake $S 'found == 0 || from[0] != 0 ||' 'found == 0 ||' 'a surface cut on the left'
mistake $S 'from[1] != 0 || to[0] != 0' 'to[0] != 0' 'a surface cut at the top'
mistake $S 'to[0] != 0 || to[1] != 0' 'to[1] != 0' 'a layer moved to the right'
mistake $S '|| to[1] != 0 ||' '||' 'a layer moved down'
mistake $S 'to[2] != (int32_t)width ||' 'width == 0 ||' 'a narrow layer'
mistake $S 'to[3] != (int32_t)height ||' 'height == 0 ||' 'a short layer'
mistake $S '|| from[2] != to[2] ||' '||' 'a layer scaled in width'
mistake $S '|| from[3] != to[3]) {' ') {' 'a layer scaled in height'
mistake $S 'memcpy(from, rec + 0x64 + 16 * i,' 'memcpy(from, rec + 0x64,' 'the first layer looked at for every one'
mistake $S 'for (; bytes >= 4; bytes -= 4, p += 4) {' 'for (; bytes >= 8; bytes -= 4, p += 4) {' 'the last pixel of a row not looked at'
mistake $S 'all = sfs_mix(all ^ h[2]);' '' 'a quarter of the pixels not looked at'
mistake $S '			h[i] = (h[i] ^ w[i]) * 0x9e3779b97f4a7c15ull;
			h[i] ^= h[i] >> 29;' '			h[i] ^= w[i];' 'pixels that changed places not seen'
mistake $S 'if (row >= SFS_ROWS_MAX) {' 'if (row > SFS_ROWS_MAX) {' 'past the end of the hashes'
mistake $S '		return false;
	}
	memcpy(to, from, bytes);' '	}
	memcpy(to, from, bytes);' 'every row written'
mistake $S '	held->hash[row] = hash;' '' 'what was written not remembered'
mistake $S 'i < SFS_ROWS_MAX && i - row < rows' 'i < SFS_ROWS_MAX && i - row + 1 < rows' 'the last row not forgotten'
mistake $S 'i < SFS_ROWS_MAX && i - row < rows' 'i - row < rows' 'forgotten past the end'
mistake $S 'if (rows == 0 || rows > SFS_ROWS_MAX) {' 'if (rows > SFS_ROWS_MAX) {' 'no rows the same picture'
mistake $S 'if (rows == 0 || rows > SFS_ROWS_MAX) {' 'if (rows == 0) {' 'more rows than there are compared'
mistake $S 'if (a->hash[i] == 0 || a->hash[i] != b->hash[i]) {' 'if (a->hash[i] != b->hash[i]) {' 'two rows nobody knows the same'
echo "sweetfb-scan-test: $n mistakes, all caught"
