#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The Pixel 10's three lens chips (drivers/camera/lga/lens/hakios.lga_lens.h) on this machine: tools/lga_lens_test.c, a model of
# their registers, their factory memory and a lens that takes its time, built against it under the address and
# undefined-behaviour sanitizers and run; then against copies with one mistake in each, and every one has to fail.
# usage: tools/lga-lens-test.sh [quick]     (quick: without the mistakes)
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/good"
cp drivers/camera/lga/*.h drivers/camera/lga/*/*.h drivers/soc/lga/cpm/*.h "$tmp/good/"
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lga_lens_test.c -o "$2"
}
build "$tmp/good" "$tmp/lga_lens_test"
"$tmp/lga_lens_test"
[ "$1" != quick ] || exit 0

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	cp -r "$tmp/good" "$tmp/bad"
	python3 - "$tmp/bad/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lga-lens-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/bad" "$tmp/bad/test"
	if timeout 60 "$tmp/bad/test" >/dev/null 2>&1; then
		echo "lga-lens-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	rm -r "$tmp/bad"
	echo "lga-lens-test: caught: $4"
}
H=hakios.lga_lens.h
mistake $H '((int)place - (int)LGA_LENS_FAR) / (int)(LGA_LENS_NEAR - LGA_LENS_FAR)' '(int)place / 1023' "iOS's whole scale on the travel"
mistake $H 'asked < least ? least : asked > most ? most : (uint16_t)asked' 'asked < least || asked > most ? (uint16_t)asked : (uint16_t)asked' 'a place outside the travel'
mistake $H 'const uint32_t may = lga_lens_may(cam, reg);' 'const uint32_t may = lga_lens_may(cam, reg) | 0xffffffffu;' 'any register written'
mistake $H '(value & ~(may & 0x7fffffffu)) != 0' '0' 'any value written'
mistake $H '{ 1, 0x24, 2, 4, 0, 65000,' '{ 1, 0x24, 2, 4, 0, 10000,' 'the main chip asked too early'
mistake $H 'static const uint8_t order[3] = { 1, 0, 2 };' 'static const uint8_t order[3] = { 0, 1, 2 };' 'the ends looking up taken first'
mistake $H 'v == 0xffff && i < 3' 'i < 1' 'an end never written believed'
mistake $H 'swap += 3)' 'swap += 4)' 'the bytes of a word only one way'
mistake $H 'far <= c->most && near <= c->most' 'c->most != 0' 'a position the chip has not'
mistake $H '(way >= LGA_LENS_LEAST_TRAVEL || way <= -LGA_LENS_LEAST_TRAVEL)' 'way != 0' 'a travel of nothing'
mistake $H 'way >= LGA_LENS_LEAST_TRAVEL || way <= -LGA_LENS_LEAST_TRAVEL' 'way >= LGA_LENS_LEAST_TRAVEL' 'a lens that counts the other way refused'
mistake $H 'return why != NULL ? why : lga_lens_wr(b, l->cam, reg, value);' '(void)why; return lga_lens_wr(b, l->cam, reg, value);' 'a command to a chip that is not ready'
mistake $H 'busy = ready != 1;' 'busy = 0;' 'the telephoto not waited for'
mistake $H '{ LGA_OIS_SERVO, LGA_OIS_SERVO_MIDDLE }, ' '' 'the stabiliser left hanging'
mistake $H 'KEEP(lga_lens_tell(b, l, LGA_OIS_SERVO, LGA_OIS_SERVO_MIDDLE << 16));' '' 'asleep with the lens held'
mistake $H 'b->power->wait_us(b->power->ctx, LGA_LENS_REST_US);' '' 'let go on the way'
mistake $H 'KEEP(lga_lens_send(b, l, l->far));' '' 'let go where it stood'
mistake $H '		(void)lga_lens_off(b, l);
' '' 'a lens that failed still driven'
mistake $H 'off <= near_enough && off >= -near_enough' 'off <= near_enough + 20000 && off >= -near_enough - 20000' 'a stuck lens believed'
mistake $H '(to & 0x3fu) << 2' 'to & 0x3fu' "the front's low bits at the wrong end"
mistake $H 'rx[1] << 8 | rx[0] : rx[0]' 'rx[0] << 8 | rx[1] : rx[0]' "the telephoto's bytes swapped"
echo "lga-lens-test: $n mistakes, all caught"
