#!/bin/sh
# SPDX-License-Identifier: MIT-0
# What the factory measured of the Pixel 10's camera modules (drivers/camera/lga/factory/hakios.lga_factory.h: read and
# judged) on this machine: tools/lga_factory_test.c built against it under the address and undefined-behaviour sanitizers and
# run against models of the four memories, which count a read of anything else and any write; then against copies with one
# mistake in each, and every one has to fail.
# usage: tools/lga-factory-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp drivers/camera/lga/*/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_factory_test.c -lm -o "$2"
}
build "$tmp/good" "$tmp/lga_factory_test"
"$tmp/lga_factory_test"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/hakios.lga_factory.h" "$1" "$2" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-factory-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad/test"
	if timeout 60 "$tmp/bad/test" >/dev/null 2>&1; then
		echo "lga-factory-test: NOT CAUGHT: $3" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "lga-factory-test: caught: $3"
}
mistake 'LGA_FACTORY_WHITE_AT    0x34u' 'LGA_FACTORY_WHITE_AT    0x30u' "the end of the memory's head read"
mistake 'LGA_FACTORY_GRID_BYTES  1772u' 'LGA_FACTORY_GRID_BYTES  1776u' "somebody else's bytes read"
mistake 'LGA_FACTORY_PIECE       8u ' 'LGA_FACTORY_PIECE       64u ' 'a message too long for the queue'
mistake 'LGA_OIS_MODULE + at / 2' 'LGA_OIS_MODULE + at' "the main chip's addresses counted in bytes"
mistake 'LGA_SEM_MODULE + at + done' 'LGA_SEM_MODULE + at' 'the same piece again and again'
mistake 'b->power->wait_us(b->power->ctx, l.chip->wait_us);' '' 'asked before the chip is awake'
mistake 'why = lga_lens_ready(b, &l);' '' 'a busy chip read'
mistake 'piece[at ^ swap] << 8 | piece[(at + 1) ^ swap]' 'piece[(at + 1) ^ swap] << 8 | piece[at ^ swap]' 'the low byte first'
mistake 'if (n[i] == 0 || n[i] == 0xffff) {' 'if (n[i] == 0) {' 'lights never written'
mistake 'if (sums && !lga_factory_sum(piece, 14 * k, 12)) {' 'if (0 && sums) {' "the lights' checksums not asked"
mistake '> said / 32 + 1' '> said' 'ratios that are not the levels'
mistake 'white[k][1] >= white[k - 1][1]' '0' 'blue not asked'
mistake 'white[k][0] <= white[k - 1][0] || white[k][1] >= white[k - 1][1]' '0' 'lights out of order'
mistake 'if (v == 0 || v == 0xffff) {' 'if (v == 0) {' 'a point never written'
mistake 'if (sums && !lga_factory_sum(piece, 0, 8 * LGA_FACTORY_POINTS)) {' 'if (0 && sums) {' "the grid's checksum not asked"
mistake 'v * 2 > left * 3 || left * 2 > v * 3 || v * 2 > above * 3 || above * 2 > v * 3' 'left * above == 0' 'a jump between neighbours'
mistake 'most * 20 < least * 21 || ' '' 'no shading taken for one'
mistake ' || most > least * 10' '' 'a grid too steep'
mistake '< g[LGA_FACTORY_HIGH / 2][LGA_FACTORY_WIDE / 2] ? LGA_FACTORY_BRIGHTNESS : LGA_FACTORY_GAIN' '> g[LGA_FACTORY_HIGH / 2][LGA_FACTORY_WIDE / 2] ? LGA_FACTORY_BRIGHTNESS : LGA_FACTORY_GAIN' 'brightness taken for a gain'
mistake 'x < 4 || x > 12 || y < 3 || y > 9' 'x + y > 99' 'a middle anywhere'
mistake 'c > 0 && is != all' '0' 'colours that do not agree'
mistake 'if (cam == LGA_CAM_MAIN && *grid != LGA_FACTORY_GOOD) {' 'if (0) {' "the main chip's other order not tried"
mistake 'for (unsigned i = 0; !f->white_good && i < 6; i++) {' 'for (unsigned i = 0; 0 && i < 6; i++) {' 'doubtful lights given'
mistake 'f->grid_is == LGA_FACTORY_NEITHER && i < 4' '0 && i < 4' 'a doubtful grid given'
echo "lga-factory-test: $n mistakes, all caught"
