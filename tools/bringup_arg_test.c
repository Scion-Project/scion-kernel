/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/bringup_arg_test.c: drivers/core/hakios.bringup_arg.h on a host (tools/bringup-arg-test.sh builds and runs it):
 * the switch of the stepped drivers (mali=, shub=, s6sy761=), the debug stop, and every old numeric spelling that the
 * images and boot lines in use carry, each with the steps it ran before the switch existed.
 */
#include <stdio.h>
#include "../drivers/core/hakios.bringup_arg.h"

static unsigned checks, failed;

static void
expect(const char *text, uint32_t stop, uint32_t top, uint32_t steps, bool deprecated)
{
	bool d = !deprecated;
	uint32_t n = hakios_bringup_steps(text, stop, top, &d);

	checks++;
	if (n != steps || d != deprecated) {
		failed++;
		printf("bringup_arg_test: \"%s\" stop %u top %u: %u steps%s, expected %u%s\n", text ? text : "(absent)", stop,
		    top, n, d ? " (deprecated)" : "", steps, deprecated ? " (deprecated)" : "");
	}
}

/* what the drivers did with the number before: 0 off, more than the top capped, else that many steps */
static uint32_t
before(uint32_t n, uint32_t top)
{
	return n > top ? top : n;
}

int
main(void)
{
	static const uint32_t tops[] = { 9, 6, 1 };     /* mali, shub, s6sy761 (a plain switch: any number but 0 is on) */
	char text[32];

	for (unsigned t = 0; t < 3; t++) {
		uint32_t top = tops[t];

		expect(NULL, 0, top, 0, false);                 /* not on the line: off */
		expect(NULL, 3, top, 0, false);                 /* a stop alone starts nothing */
		expect("on", 0, top, top, false);
		expect("yes", 0, top, top, false);
		expect("off", 0, top, 0, false);
		expect("no", 0, top, 0, false);
		expect("off", 2, top, 0, false);
		expect("", 0, top, 0, false);
		expect("o", 0, top, 0, false);
		expect("onn", 0, top, 0, false);
		expect("On", 0, top, 0, false);
		expect("9x", 0, top, 0, false);
		expect("-1", 0, top, 0, false);
		expect("0x", 0, top, 0, false);
		expect("99999999999999999999", 0, top, top, false);
		/* every old number is what it was */
		for (uint32_t n = 0; n <= 40; n++) {
			snprintf(text, sizeof(text), "%u", n);
			expect(text, 0, top, before(n, top), n > 0 && n < top);
			snprintf(text, sizeof(text), "0x%x", n);
			expect(text, 0, top, before(n, top), n > 0 && n < top);
			snprintf(text, sizeof(text), "0X%X", n);
			expect(text, 0, top, before(n, top), n > 0 && n < top);
		}
		/* the stop: only ever earlier, never past the top, 0 is none */
		for (uint32_t stop = 0; stop <= top + 3; stop++) {
			expect("on", stop, top, stop == 0 || stop > top ? top : stop, false);
			for (uint32_t n = 1; n <= top + 2; n++) {
				uint32_t was = before(n, top);

				snprintf(text, sizeof(text), "%u", n);
				expect(text, stop, top, stop != 0 && stop < was ? stop : was, n < top);
			}
		}
	}
	/* the lines in use: the S9's iOS 27 default line and its 16.5 configuration, the S8's */
	expect("6", 0, 6, 6, false);    /* shub=6 */
	expect("9", 0, 9, 9, false);    /* mali=9 */
	expect("1", 0, 1, 1, false);    /* s6sy761=1 */
	printf("bringup_arg_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
