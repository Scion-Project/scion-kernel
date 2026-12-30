#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The CS35L43 speaker amplifier as this kernel sets it up, holds it back and turns it on (drivers/audio/codec/cs35l43/
# hakios.cs35l43.h; what the Pixel 10's amplifier driver, drivers/audio/codec/cs35l43/hakios.lga_amp.c, is made of) on this
# machine: tools/cs35l43_test.c built against it under the address and undefined-behaviour sanitizers and run against a
# model of the chip that works out how loud it could be after every message. The headers are plain C.
# Then the same test against copies of the headers with one mistake in each: every one has to fail, or the test
# would not have caught that mistake.
# usage: tools/cs35l43-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" tools/cs35l43_test.c -o "$2"
}
build drivers/audio/codec/cs35l43 "$tmp/cs35l43_test"
"$tmp/cs35l43_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/audio/codec/cs35l43/hakios.cs35l43*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("cs35l43-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "cs35l43-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "cs35l43-test: caught: $4"
}
H=hakios.cs35l43.h
R=hakios.cs35l43_regs.h
mistake $H 'uint32_t address = write ? reg : reg | CS35L43_READ;' 'uint32_t address = write ? reg | CS35L43_READ : reg;' 'a read sent as a write'
mistake $H 'tx[6 + i] = write' 'tx[9 - i] = write' 'a value least significant byte first'
mistake $H '	tx[4] = tx[5] = 0;
' '' 'what was in the two empty bytes sent'
mistake $H 'return code >= 0x400 ? code - 0x800 : code;' 'return code;' 'the volume read without its sign'
mistake $H '#define CS35L43_GAIN_MAX_DB     5u' '#define CS35L43_GAIN_MAX_DB     6u' 'a cap of 6 dB'
mistake $H '#define CS35L43_VOLUME_MAX      (-96)' '#define CS35L43_VOLUME_MAX      (-95)' 'a cap an eighth of a dB higher'
mistake $H '#define CS35L43_MUTE            (-817)' '#define CS35L43_MUTE            (-816)' '-102 dB taken for silence'
mistake $H 'CS35L43_BLOCK_WATCH, CS35L43_BLOCK_WATCH, CS35L43_BLOCK_BOOST, 0, 0 },' 'CS35L43_BLOCK_WATCH, CS35L43_BLOCK_WATCH, 0, 0, 0 },' 'the boost allowed on'
mistake $H 'CS35L43_BLOCK_WATCH, CS35L43_BLOCK_WATCH, CS35L43_BLOCK_BOOST, 0, 0 },' 'CS35L43_BLOCK_WATCH, 0, CS35L43_BLOCK_BOOST, 0, 0 },' 'the measurements allowed off'
mistake $H 'CS35L43_PEAK_MASK, 0, 0, CS35L43_PEAK_MASK, CS35L43_PEAK_MAX }' 'CS35L43_PEAK_MASK, 0, 0, 0, 0 }' 'any peak current allowed'
mistake $H 'CS35L43_PORT_TX, 0, CS35L43_PORT_TX, 0, 0 }' 'CS35L43_PORT_TX, 0, 0, 0, 0 }' 'the chip allowed to talk on the port'
mistake $H 'CS35L43_PORT_CLOCKS, 0, CS35L43_PORT_CLOCKS, 0, 0 }' 'CS35L43_PORT_CLOCKS, 0, 0, 0, 0 }' 'the chip allowed to drive the clocks'
mistake $H 'CS35L43_AMP_RAMP, CS35L43_AMP_HPF, CS35L43_AMP_INVERT, 0, 0 }' 'CS35L43_AMP_RAMP, 0, CS35L43_AMP_INVERT, 0, 0 }' 'the high-pass filter allowed out'
mistake $H 'CS35L43_AMP_RAMP, CS35L43_AMP_HPF, CS35L43_AMP_INVERT, 0, 0 }' 'CS35L43_AMP_RAMP, CS35L43_AMP_HPF, 0, 0, 0 }' 'the output allowed inverted'
mistake $H 'CS35L43_ERRATUM_VALUE, ~CS35L43_ERRATUM_VALUE, 0, 0 }' 'CS35L43_ERRATUM_VALUE, 0, 0, 0 }' 'other values allowed in the erratum'
mistake $H 'CS35L43_DC_WATCH_LEVEL, CS35L43_DC_WATCH_ON, 0, CS35L43_DC_WATCH_LEVEL' 'CS35L43_DC_WATCH_LEVEL, 0, 0, CS35L43_DC_WATCH_LEVEL' 'the DC watchdog allowed off'
mistake $H 'CS35L43_DC_WATCH_LEVEL, CS35L43_DC_WATCH_1 }' 'CS35L43_DC_WATCH_LEVEL, 2 * CS35L43_DC_WATCH_1 }' 'the DC watchdog allowed duller'
mistake $H '(value & r->capped) > r->cap' '(value & r->capped) > 2 * r->cap' 'caps twice as high'
mistake $H '(cs35l43_volume_of(value) <= CS35L43_VOLUME_MAX && cs35l43_volume_of(value) >= CS35L43_MUTE)' '(cs35l43_volume_of(value) >= CS35L43_MUTE)' 'no cap on the volume a register may hold'
mistake $H '(mask & ~r->may) != 0 || (bits & ~mask) != 0' '(bits & ~mask) != 0' 'bits outside a register list written'
mistake $H '(mask & ~r->may) != 0 || (bits & ~mask) != 0' '(mask & ~r->may) != 0' 'bits outside the mask written'
mistake $H '	value = (value & ~mask) | bits;' '	value = bits;' 'the bits beside the field lost'
mistake $H 'return (got & mask) == bits ? NULL :' 'return bits <= mask ? NULL :' 'a write that did not take not noticed'
mistake $H '	if (!cs35l43_may_hold(reg, value)) {
		return "a value this driver never gives the amplifier";
	}
	cs35l43_frame' '	cs35l43_frame' 'the value not looked at before it is written'
mistake $H '	if (why == NULL) {
		why = cs35l43_fault(event1);
	}
' '' 'a tripped protection not reported'
mistake $H '(event2 & (CS35L43_EV_NO_CLOCK | CS35L43_EV_UNLOCKED)) != 0' '(event2 & CS35L43_EV_UNLOCKED) != 0' 'a clock that went away not noticed'
mistake $H 'if (s->id == 0 || s->id == 0xffffffffu) {' 'if (s->id == 0) {' 'a line nobody drives taken for another chip'
mistake $H 'if (s->id != CS35L43_ID_SHORT && s->id != CS35L43_ID_LONG) {' 'if (s->id >> 24 != 0) {' 'any chip taken for this one'
mistake $H '(s->event3 & CS35L43_EV_OTP) != 0' '(s->event3 & 1) != 0' 'a chip without its trim taken'
mistake $H '*windows = (uint32_t)clocks[i].second << 12 | clocks[i].first;' '*windows = (uint32_t)clocks[i].first << 12 | clocks[i].second;' 'the two windows swapped'
mistake $H '{ 6144000, 0x28, 18, 33 }' '{ 6144000, 0x29, 18, 33 }' 'another code for the phone clock'
mistake $H '((uint32_t)p->slot + 1) * p->slot_bits >' '(uint32_t)p->slot * p->slot_bits >' 'a slot past the end of the frame'
mistake $H 'p->sample_bits > p->slot_bits ||' 'p->sample_bits > 32 ||' 'samples wider than their slot'
mistake $H '		{ CS35L43_GLOBAL_EN, 1, 0 },
		{ CS35L43_BLOCK_EN' '		{ CS35L43_BLOCK_EN' 'set up while on'
mistake $H '{ CS35L43_REFCLK, CS35L43_REFCLK_OPEN, CS35L43_REFCLK_OPEN },' '{ CS35L43_REFCLK, CS35L43_REFCLK_OPEN, 0 },' 'the clock changed with the PLL loop closed'
mistake $H '		{ CS35L43_REFCLK, CS35L43_REFCLK_OPEN, 0 },
' '' 'the PLL loop left open'
mistake $H '		{ CS35L43_ERRATUM, 0xffffffffu, CS35L43_ERRATUM_VALUE },
' '' 'the erratum left out'
mistake $H '(uint32_t)p->slot_bits << 24 | (uint32_t)p->slot_bits << 16 }' '(uint32_t)p->sample_bits << 24 | (uint32_t)p->sample_bits << 16 }' 'slots as wide as a sample'
mistake $H 'CS35L43_PORT_RX1 },' 'CS35L43_PORT_RX },' 'channels nobody asked for received'
mistake $H '	const char *why = cs35l43_held(c);
	if (why == NULL) {
		why = cs35l43_volume(c, CS35L43_MUTE);' '	const char *why = NULL;
	if (why == NULL) {
		why = cs35l43_volume(c, CS35L43_MUTE);' 'turned on without looking whether its limits are there'
mistake $H 'CS35L43_BOOST_PEAK, CS35L43_DC_WATCH, CS35L43_ERRATUM };' 'CS35L43_BOOST_PEAK, CS35L43_ERRATUM };' 'the DC watchdog not looked for before turning on'
mistake $H 'CS35L43_EV_LOCKED | CS35L43_EV_UNLOCKED | CS35L43_EV_NO_CLOCK);' 'CS35L43_EV_UNLOCKED | CS35L43_EV_NO_CLOCK);' 'an old lock taken for one'
mistake $H '	if (why == NULL && !(event2 & CS35L43_EV_LOCKED)) {
		why = "no bit clock at the amplifier'\''s port";
	}
' '' 'the output stage on without a clock'
mistake $H '#define CS35L43_LOCK_POLLS      20u' '#define CS35L43_LOCK_POLLS      2u' 'the PLL not waited for'
mistake $H '		why = cs35l43_check(c);
	}
	if (why == NULL) {
		why = cs35l43_volume(c, eighths);' '	}
	if (why == NULL) {
		why = cs35l43_volume(c, eighths);' 'the volume up without looking for a trip'
mistake $H '	if (why != NULL) {
		(void)cs35l43_stop(c);
	}
	return why;' '	(void)c;
	return why;' 'left on after a failure'
mistake $H '		why = cs35l43_update(c, CS35L43_GLOBAL_EN, 1, 1);' '		why = cs35l43_update(c, CS35L43_BLOCK_EN, CS35L43_BLOCK_AMP, CS35L43_BLOCK_AMP);
		if (why == NULL) {
			why = cs35l43_update(c, CS35L43_GLOBAL_EN, 1, 1);
		}' 'the output stage on with the first half'
mistake $H 'const char *why = eighths > CS35L43_VOLUME_MAX || eighths < CS35L43_MUTE ? "a value this driver never gives the amplifier" :
	    cs35l43_update' 'const char *why = cs35l43_update' 'the output stage on for a volume that is refused'
mistake $H '	c->wait_us(c->ctx, 1000);
	why = cs35l43_update(c, CS35L43_GLOBAL_EN, 1, 0);' '	why = cs35l43_update(c, CS35L43_GLOBAL_EN, 1, 0);' 'the chip off the moment its output stage is'
mistake $H 'why = cs35l43_forget(c, CS35L43_EV_DOWN, 0);' 'why = NULL;' 'an old power-down taken for this one'
mistake $H '*why = cs35l43_update(c, CS35L43_BLOCK_EN, CS35L43_BLOCK_AMP, 0);' '*why = NULL;' 'the chip turned off with its output stage on'
mistake $R '#define   CS35L43_AMP_HPF       (1u << 15)' '#define   CS35L43_AMP_HPF       (1u << 13)' 'another bit for the filter'
mistake $R '#define   CS35L43_EV_AMP_SHORT  (1u << 27)' '#define   CS35L43_EV_AMP_SHORT  (1u << 25)' 'another bit for a short'
mistake $R '#define   CS35L43_GAIN_SHIFT    5' '#define   CS35L43_GAIN_SHIFT    6' 'the gain a bit too high'
mistake $R '#define   CS35L43_BLOCK_BOOST   (3u << 4)' '#define   CS35L43_BLOCK_BOOST   (1u << 4)' 'half of the boost field looked at'
echo "cs35l43-test: $n mistakes, all caught"
