/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.bringup_arg.h: the switch of a driver that was brought up in numbered steps.
 *
 * Three drivers were written a step at a time on the phone, and their boot argument was the number of steps to run:
 * mali=9, shub=6, s6sy761_steps=6. The number was the interface long after the bring-up ended: to turn the sensor hub
 * on one had to know that it has six steps. Now each has a plain switch and, apart from it, a place to stop early for
 * someone debugging the bring-up:
 *
 *   <name>=on  (or yes)      the driver runs: all its steps
 *   <name>=off (or no, 0)    it does not; so does a line without the argument
 *   <name>_stop=N            with the switch on: stop after step N (0 or absent: no stop)
 *
 * The numbers are still taken, so the images and boot lines that exist go on working, and are deprecated:
 *   <name>=TOP or more       on  (mali=9, shub=6)
 *   <name>=N below TOP       on, stopped after step N, as <name>=on <name>_stop=N
 *   <name> alone, no value   step 1, as before (XNU hands "1" for a name with no value)
 * A value that is neither one of the words nor a decimal or 0x number is off.
 *
 * This is the whole of it, with no kernel header, so that tools/bringup-arg-test.sh builds it on a host. The driver
 * reads its own arguments (PE_parse_boot_arg_str and PE_parse_boot_argn with the names as literals, which is how
 * tools/boot-args.py finds them) and hands the text here.
 */
#ifndef HAKIOS_BRINGUP_ARG_H
#define HAKIOS_BRINGUP_ARG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static inline bool
hakios_bringup_word(const char *text, const char *word)
{
	while (*word != 0 && *text == *word) {
		text++;
		word++;
	}
	return *word == 0 && *text == 0;
}

/* a whole number, decimal or 0x hexadecimal, as the boot line's numbers are written; false for anything else */
static inline bool
hakios_bringup_number(const char *text, uint32_t *out)
{
	uint64_t v = 0;
	unsigned base = 10, digits = 0;

	if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
		base = 16;
		text += 2;
	}
	for (; *text != 0; text++, digits++) {
		unsigned d;

		if (*text >= '0' && *text <= '9') {
			d = (unsigned)(*text - '0');
		} else if (base == 16 && *text >= 'a' && *text <= 'f') {
			d = (unsigned)(*text - 'a') + 10;
		} else if (base == 16 && *text >= 'A' && *text <= 'F') {
			d = (unsigned)(*text - 'A') + 10;
		} else {
			return false;
		}
		v = v * base + d;
		if (v > 0xffffffffull) {
			v = 0xffffffffull;
		}
	}
	*out = (uint32_t)v;
	return digits > 0;
}

/*
 * How many steps to run: 0 (the driver is off) to `top` (all of it).
 * `text` is the switch's value, NULL when the line does not name it; `stop` is <name>_stop's (0: none).
 * *deprecated is set when the value was a number of steps below `top` (the caller says so in its log).
 */
static inline uint32_t
hakios_bringup_steps(const char *text, uint32_t stop, uint32_t top, bool *deprecated)
{
	uint32_t n = 0;

	*deprecated = false;
	if (text == NULL) {
		return 0;
	}
	if (hakios_bringup_word(text, "on") || hakios_bringup_word(text, "yes")) {
		n = top;
	} else if (hakios_bringup_word(text, "off") || hakios_bringup_word(text, "no")) {
		return 0;
	} else if (!hakios_bringup_number(text, &n)) {
		return 0;                       /* not a word of ours and not a number: off */
	} else if (n == 0) {
		return 0;
	} else if (n >= top) {
		n = top;
	} else {
		*deprecated = true;
	}
	if (stop != 0 && stop < n) {
		n = stop;
	}
	return n;
}

#endif /* HAKIOS_BRINGUP_ARG_H */
