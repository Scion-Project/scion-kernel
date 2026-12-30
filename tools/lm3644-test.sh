#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The LM3644 flash LED driver as this kernel's flashlight (drivers/camera/flash/hakios.lm3644.h; what the Pixel 10's
# flash driver, drivers/camera/flash/hakios.lga_flash.c, is made of) on this machine: tools/lm3644_test.c built against it under the
# address and undefined-behaviour sanitizers and run against a model of the chip that works out each LED's current. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/lm3644-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/lm3644_test.c -o "$2"
}
build drivers/camera/flash "$tmp/lm3644_test"
"$tmp/lm3644_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/camera/flash/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("lm3644-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "lm3644-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "lm3644-test: caught: $4"
}
H=hakios.lm3644.h
mistake $H 'return ((uint32_t)(code & LM3644_CODE_MASK) * 1400u + 977u) * (tt ? 2u : 1u);' 'return ((uint32_t)(code & LM3644_CODE_MASK) * 1400u + 977u) * (tt ? 1u : 1u);' 'the TT taken for half the current it gives'
mistake $H 'return ((uint32_t)(code & LM3644_CODE_MASK) * 1400u + 977u) * (tt ? 2u : 1u);' 'return ((uint32_t)(code & LM3644_CODE_MASK) * 1400u) * (tt ? 2u : 1u);' 'the least step left out of the current'
mistake $H 'return ((uint32_t)(code & LM3644_CODE_MASK) * 1400u + 977u) * (tt ? 2u : 1u);' 'return ((uint32_t)code * 1400u + 977u) * (tt ? 2u : 1u);' 'the follow bit counted as current'
mistake $H '	if (ua > LM3644_UA_MAX) {
		ua = LM3644_UA_MAX;
	}
' '' 'a code for more than 100 mA given'
mistake $H 'lm3644_ua(tt, (uint8_t)c) <= ua; c++) {' 'lm3644_ua(tt, (uint8_t)c) < ua; c++) {' 'a current that is exactly a step rounded a step down'
mistake $H 'lm3644_ua(tt, (uint8_t)c) <= ua; c++) {' 'lm3644_ua(tt, (uint8_t)(c + 1)) <= ua; c++) {' 'the least step never given'
mistake $H '#define LM3644_UA_MAX           100000u' '#define LM3644_UA_MAX           179000u' 'the cap at the chip own most'
mistake $H '#define   LM3644_EN_TORCH       0x08' '#define   LM3644_EN_TORCH       0x0c' 'flash mode where torch mode was meant'
mistake $H '#define   LM3644_EN_TORCH       0x08' '#define   LM3644_EN_TORCH       0x04' 'IR mode where torch mode was meant'
mistake $H 'return value == LM3644_EN_RESET || ((value & ~LM3644_LEDS) == (LM3644_EN_TX | LM3644_EN_TORCH) && (value & LM3644_LEDS) != 0);' 'return value == LM3644_EN_RESET || ((value & LM3644_EN_MODE_MASK) == LM3644_EN_TORCH && (value & LM3644_LEDS) != 0);' 'the strobe and torch pins let through'
mistake $H 'return value == LM3644_EN_RESET || ((value & ~LM3644_LEDS) == (LM3644_EN_TX | LM3644_EN_TORCH) && (value & LM3644_LEDS) != 0);' 'return value == LM3644_EN_RESET || (value & ~LM3644_LEDS) == (LM3644_EN_TX | LM3644_EN_TORCH);' 'torch mode with no LED let through'
mistake $H 'return (value & LM3644_TORCH_FOLLOW) == 0 && lm3644_ua(tt, value) <= LM3644_UA_MAX;' 'return lm3644_ua(tt, value) <= LM3644_UA_MAX;' 'the follow bit let through'
mistake $H 'return (value & LM3644_TORCH_FOLLOW) == 0 && lm3644_ua(tt, value) <= LM3644_UA_MAX;' 'return (value & LM3644_TORCH_FOLLOW) == 0 && lm3644_ua(tt, value) <= 2 * LM3644_UA_MAX;' 'twice the cap let through'
mistake $H '	case LM3644_TORCH1:
	case LM3644_TORCH2:
		return' '	case LM3644_TORCH1:
	case LM3644_TORCH2:
	case 0x03:
		return' 'a flash current register let through'
mistake $H '	if (!lm3644_may_put(tt, reg, value)) {' '	if (!lm3644_may_put(tt, reg, value) && reg > 0x0f) {' 'the list of writes not asked for the chip own registers'
mistake $H 'if (s->device != LM3644_IS_LM3644 && s->device != LM3644_IS_LM3644TT) {' 'if (s->device == 0) {' 'any chip taken for the LM3644'
mistake $H 's->tt = s->device == LM3644_IS_LM3644TT;' 's->tt = false;' 'the TT not told from the LM3644'
mistake $H '(why = l->rd(l->ctx, LM3644_TORCH2, &s->torch2)) != NULL || (why = l->rd(l->ctx, LM3644_FLAGS1, &s->flags1)) != NULL) {' '(why = l->rd(l->ctx, LM3644_TORCH2, &s->torch2)) != NULL) {' 'the first flags not read in a look'
mistake $H 'return lm3644_put(l, false, LM3644_ENABLE, LM3644_EN_RESET);' 'return lm3644_put(l, false, LM3644_ENABLE, LM3644_EN_TX | LM3644_EN_TORCH | LM3644_EN_LED1);' 'dark leaves an LED lit'
mistake $H 'if ((leds & LM3644_LEDS) == 0 || (leds & ~LM3644_LEDS) != 0) {' 'if ((leds & LM3644_LEDS) == 0) {' 'bits that are not LEDs taken'
mistake $H '	if ((why = lm3644_dark(l)) != NULL) {
		return why;
	}
	/* both currents' '	/* both currents' 'a current changed while lit'
mistake $H '(why = lm3644_put(l, s->tt, LM3644_TORCH1, code)) == NULL && (why = lm3644_put(l, s->tt, LM3644_TORCH2, code)) == NULL) {' '(why = lm3644_put(l, s->tt, LM3644_TORCH1, code)) == NULL) {' 'LED2 left at the code it had'
mistake $H '(why = lm3644_put(l, s->tt, LM3644_TORCH1, code)) == NULL && (why = lm3644_put(l, s->tt, LM3644_TORCH2, code)) == NULL) {' '(why = lm3644_put(l, s->tt, LM3644_TORCH2, code)) == NULL) {' 'LED1 left at its reset code with LED2 following it'
mistake $H '(why = lm3644_put(l, s->tt, LM3644_TORCH1, code)) == NULL && (why = lm3644_put(l, s->tt, LM3644_TORCH2, code)) == NULL) {' '(why = lm3644_put(l, false, LM3644_TORCH1, code)) == NULL && (why = lm3644_put(l, false, LM3644_TORCH2, code)) == NULL) {' 'the TT held to the LM3644 cap: twice the current'
mistake $H '&& got != want) {
		why = "the flash chip did not keep torch mode";' '&& got != want) {
		why = NULL;' 'a chip that dropped torch mode counted as lit'
mistake $H '#define   LM3644_F1_FAULT       0x76' '#define   LM3644_F1_FAULT       0x74' 'under-voltage not a fault'
mistake $H '#define   LM3644_F1_FAULT       0x76' '#define   LM3644_F1_FAULT       0x7e' 'the current limit flag taken for a fault'
mistake $H '#define   LM3644_F2_FAULT       0x03' '#define   LM3644_F2_FAULT       0x01' 'over-voltage not a fault'
mistake $H '	if (why != NULL) {
		(void)lm3644_dark(l);
	}
	return why;' '	return why;' 'left as it is after a failure'
echo "lm3644-test: $n mistakes, all caught"
