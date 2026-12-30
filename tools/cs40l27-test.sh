#!/bin/sh
# SPDX-License-Identifier: MIT-0
# The CS40L27 as the Pixel 10's vibration motor's driver (drivers/haptic/cs40l27/hakios.cs40l27.h and hakios.cs40l27_regs.h; what
# drivers/haptic/cs40l27/hakios.lga_haptic.c is made of) on this machine: tools/cs40l27_test.c built against them under the address
# and undefined-behaviour sanitizers and run against a model of the chip. The headers are plain C. Then the same test against copies
# of the headers with one mistake in each: every one has to fail, or the test would not have caught that mistake.
# usage: tools/cs40l27-test.sh
set -e
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
build() {       # build <include dir> <output>
	cc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I "$1" -I drivers/haptic \
	    tools/cs40l27_test.c -o "$2"
}
build drivers/haptic/cs40l27 "$tmp/cs40l27_test"
"$tmp/cs40l27_test"

n=0
mistake() {     # mistake <file> <text as it is> <text with the mistake> <what it is>
	n=$((n + 1))
	mkdir "$tmp/m$n"
	cp drivers/haptic/cs40l27/*.h "$tmp/m$n/"
	python3 - "$tmp/m$n/$1" "$2" "$3" <<'PY'
import sys
path, was, bad = sys.argv[1:]
text = open(path).read()
if text.count(was) != 1:
    sys.exit("cs40l27-test: the line of a mistake is not there exactly once: " + was)
open(path, "w").write(text.replace(was, bad))
PY
	build "$tmp/m$n" "$tmp/m$n/test"
	if timeout 60 "$tmp/m$n/test" >/dev/null 2>&1; then
		echo "cs40l27-test: NOT CAUGHT: $4" >&2
		exit 1
	fi
	echo "cs40l27-test: caught: $4"
	rm -rf "$tmp/m$n"
}
H=hakios.cs40l27.h
R=hakios.cs40l27_regs.h
# the limits
mistake $H '#define CS40L27_BOOST_MV_MOST   8000u' '#define CS40L27_BOOST_MV_MOST   11000u' 'the boost at the chip own most'
mistake $H '#define CS40L27_COIL_MA         1500u' '#define CS40L27_COIL_MA         4500u' 'the coil at the chip own default current'
mistake $H '.cap_default = 6000' '.cap_default = 10000' 'the usual cap at the hardest'
mistake $H '.run_ms_hard = 1000' '.run_ms_hard = 10000' 'a run of ten seconds allowed'
mistake $H '#define CS40L27_SLICE_MS        100u' '#define CS40L27_SLICE_MS        400u' 'a wave left to itself for longer than was tried'
mistake $H '(((mv) - 2500u) / 50u)' '(((mv) - 2500u) / 25u)' 'the boost step taken for half of it'
mistake $H '((CS40L27_COIL_MA - 800u) / 50u)' '(CS40L27_COIL_MA / 50u)' 'the least current left out of the coil code'
mistake $H '	strength = strength > HAPTIC_FULL ? HAPTIC_FULL : strength;
' '' 'a strength over full taken'
# the list of writes
mistake $H 'value < CS40L27_CMD_ROM_WAVE + CS40L27_ROM_WAVES);' 'value <= CS40L27_CMD_ROM_WAVE + 0x85u);' 'waves the ROM does not have let through'
mistake $H 'value == CS40L27_CMD_STOP ||' 'value >= CS40L27_CMD_STOP ||' 'the calibration commands let through'
mistake $H 'return (changed & ~CS40L27_PLL_OPEN) == 0 && (value & CS40L27_PLL_OPEN) != 0;' 'return (value & CS40L27_PLL_OPEN) != 0;' 'the clock source let through'
mistake $H 'return (changed & ~CS40L27_PLL_OPEN) == 0 && (value & CS40L27_PLL_OPEN) != 0;' 'return (changed & ~CS40L27_PLL_OPEN) == 0;' 'closing the PLL let through'
mistake $H ' && value <= CS40L27_BOOST_CODE(CS40L27_BOOST_MV_MOST);' ';' 'any boost voltage let through'
mistake $H 'return (changed & ~CS40L27_VBST_LIMIT) == 0 && (value & CS40L27_VBST_LIMIT) != 0;' 'return (changed & ~CS40L27_VBST_LIMIT) == 0;' 'taking the ceiling away let through'
mistake $H 'return value == CS40L27_COIL_CODE;' 'return value >= CS40L27_COIL_CODE;' 'any coil current let through'
mistake $H 'return (changed & ~CS40L27_BST_DCM_ON) == 0 && (value & CS40L27_BST_DCM_ON) == 0;' 'return (value & CS40L27_BST_DCM_ON) == 0;' 'the boost own tuning let through'
mistake $H 'return (changed & ~CS40L27_OFF_IS_HIZ) == 0 && (value & CS40L27_OFF_IS_HIZ) != 0;' 'return (value & CS40L27_OFF_IS_HIZ) != 0;' 'the DAC test register let through'
mistake $H 'return value == CS40L27_FAULTS;' 'return true;' 'events that are not ours cleared'
mistake $H '(reg == rom->pin_press || reg == rom->pin_release) && value == CS40L27_NO_WAVE;' '(reg == rom->pin_press || reg == rom->pin_release);' 'a wave put on the trigger pin'
mistake $H '(reg == rom->pin_press || reg == rom->pin_release) && value == CS40L27_NO_WAVE;' 'reg >= rom->pin_press && value == CS40L27_NO_WAVE;' 'the rest of the DSP memory let through'
mistake $H '	if (!cs40l27_may_write(c->rom, reg, was, value)) {' '	if (!cs40l27_may_write(c->rom, reg, was, value) && reg != 0x40u) {' 'the test key let through'
# the messages
mistake $H '	out[0] = (uint8_t)(v >> 24);
	out[1] = (uint8_t)(v >> 16);' '	out[0] = (uint8_t)(v >> 16);
	out[1] = (uint8_t)(v >> 24);' 'the bytes in another order'
mistake $H '#define CS40L27_TRIES           3u' '#define CS40L27_TRIES           2u' 'too few tries to wake a hibernating chip'
mistake $H 'return (now & mask) == bits ? NULL : "a register of the haptic chip did not keep what was written";' '(void)now;
	return NULL;' 'a register that did not take a setting not seen'
mistake $H '(now & 0xFFu) == value ? NULL : "a limit' 'now != ~value ? NULL : "a limit' 'a limit that did not take not seen'
mistake $H '(was & ~mask) | bits)' 'bits)' 'the bits beside a setting lost'
mistake $H 'if (why == NULL && left == 0) {' 'if (why == NULL) {' 'a command counted as taken before it is'
# waking
mistake $H 'if (c->device != CS40L27_DEVID_L27A) {' 'if (c->device == 0) {' 'any chip taken for a CS40L27'
mistake $H 'if (cs40l27_roms[i].revision == c->revision) {' 'if (cs40l27_roms[i].revision == c->revision || i == 3) {' 'an unknown revision taken for the last known'
mistake $H '(state & 0xFFu) == CS40L27_PS_ACTIVE || (lock & CS40L27_STAY_LOCKED) != 0' '(state & 0xFFu) >= CS40L27_PS_STANDBY' 'standby taken for awake'
mistake $H '(state & 0xFFu) == CS40L27_PS_ACTIVE || (lock' '(lock' 'an active chip taken for one asleep'
mistake $H '		c->sleep_ms(c->ctx, CS40L27_WAKE_STEP_MS);
' '' 'no time given to wake'
mistake $H '(why = cs40l27_set(c, CS40L27_REFCLK_INPUT, CS40L27_PLL_OPEN, CS40L27_PLL_OPEN)) != NULL ||' '' 'the PLL left closed'
mistake $H '	if (program != CS40L27_RUNNING) {' '	if (program == ~0u) {' 'a program that does not run not seen'
mistake $H '(why = cs40l27_put(c, c->rom->pin_press, 0, CS40L27_NO_WAVE)) != NULL ||' '' 'the pin press wave left'
mistake $H '(why = cs40l27_put(c, c->rom->pin_release, 0, CS40L27_NO_WAVE)) != NULL ||' '' 'the pin release wave left'
mistake $H '(why = cs40l27_set(c, CS40L27_DAC_MSM, CS40L27_OFF_IS_HIZ, CS40L27_OFF_IS_HIZ)) != NULL ||' '' 'the output held when off'
mistake $H '(why = cs40l27_set(c, CS40L27_BST_DCM, CS40L27_BST_DCM_ON, 0)) != NULL ||' '' 'the boost mode the board has off left on'
mistake $H '(why = cs40l27_fill(c, CS40L27_BST_IPK, CS40L27_COIL_CODE)) != NULL ||' '' 'the coil current not held'
mistake $H '(why = cs40l27_fill(c, CS40L27_VBST_CTL_1, cs40l27_boost_code(0))) != NULL ||' '' 'the ceiling left at 11 V after waking'
mistake $H '(why = cs40l27_set(c, CS40L27_VBST_CTL_2, CS40L27_VBST_LIMIT, CS40L27_VBST_LIMIT)) != NULL ||' '' 'the ceiling not in force'
mistake $H '(why = cs40l27_put(c, CS40L27_EINT_1, 0, CS40L27_FAULTS)) != NULL ||' '' 'an old fault not cleared'
mistake $H '	    (why = cs40l27_check(c)) != NULL) {     /* a fault that comes straight back */' '	    false) {' 'a lasting fault let through'
mistake $H '	if (c->awake) {
		return NULL;
	}' '' 'set up again when awake'
# playing
mistake $H '	if (!c->awake) {
		return "the haptic chip has not been woken";
	}' '' 'a wave from a chip that is not set up'
mistake $H '	if (wave >= CS40L27_ROM_WAVES) {
		return "no such wave in the haptic chip'"'"'s ROM";
	}
	if ((why = cs40l27_stop(c)) != NULL ||' '	if (' 'the ceiling moved while a wave plays'
mistake $H 'cs40l27_boost_code(strength))) != NULL) {' 'cs40l27_boost_code(strength / 2))) != NULL) {' 'half the strength'
mistake $H 'return cs40l27_command(c, CS40L27_CMD_ROM_WAVE + wave);' 'return cs40l27_command(c, CS40L27_CMD_ROM_WAVE + (wave & 0x1Fu));' 'another wave than asked for'
mistake $H '	c->playing = true;                      /* even if the command then seems lost: it is stopped all the same */
	return cs40l27_command(c, CS40L27_CMD_ROM_WAVE + wave);' '	why = cs40l27_command(c, CS40L27_CMD_ROM_WAVE + wave);
	c->playing = why == NULL;
	return why;' 'a wave whose start was not confirmed forgotten'
mistake $H '	if (why == NULL) {
		c->playing = false;
	}
	return why;' '	c->playing = false;
	return why;' 'a stop that failed counted as one'
mistake $H '	const char *why = cs40l27_stop(c);

	if (why != NULL || !c->awake) {' '	const char *why = NULL;

	if (why != NULL || !c->awake) {' 'asleep with a wave playing'
mistake $H '	c->awake = false;
	return cs40l27_put' '	return cs40l27_put' 'a sleeping chip taken for awake'
mistake $H 'return cs40l27_put(c, CS40L27_MBOX, 0, CS40L27_CMD_SLEEP);' 'return cs40l27_command(c, CS40L27_CMD_SLEEP);' 'woken by asking whether it sleeps'
# the registers
mistake $R '#define   CS40L27_FAULTS        (CS40L27_BST_OVP | CS40L27_BST_UVP |' '#define   CS40L27_FAULTS        (CS40L27_BST_OVP |' 'an under-voltage not a fault'
mistake $R '#define   CS40L27_AMP_ERR       (1u << 27)' '#define   CS40L27_AMP_ERR       (1u << 23)' 'the coil limit at work taken for a short'
mistake $R '#define   CS40L27_CMD_STOP      0x05000000u' '#define   CS40L27_CMD_STOP      0x05000001u' 'another stop command'
mistake $R '{ 0xB2, 0x02801F98u, 0x02801FA8u,' '{ 0xB2, 0x02801F98u, 0x02801FA0u,' 'the wrong lock read'
mistake $R '{ 0xB1, 0x02800370u,' '{ 0xB1, 0x02801F98u,' 'the older ROM read by the newer one map'
echo "cs40l27-test: $n mistakes, all caught"
