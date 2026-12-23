/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.s5400_user.h: which questions a program may put to the Pixel 10's modem through /dev/scion-modem (hakios.cell_dev.h). A
 * list of what may, not of what may not: the modem also takes orders that write its non-volatile memory, change its identity or
 * what card it accepts, or start it over, and more than anybody here knows. Plain C, no kernel. Host test:
 * tools/modem/s5400-codec-test.sh.
 *
 * The numbers are those scion-phoned asks (userland/src/phone/sit_wire.h, with their sources): kept the same by hand.
 */
#ifndef HAKIOS_S5400_USER_H
#define HAKIOS_S5400_USER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.s5400_ril.h"

#define S5400_USER_MOST         983u            /* the longest of them */

/* `may_radio`: the owner's leave for the radio (s5400_radio=1), without which it can only be told to be off */
static inline bool
s5400_user_may(const uint8_t *m, uint32_t n, bool may_radio)
{
	static const uint16_t may[] = {
		0x0000, 0x0001, 0x0004, 0x0008,         /* calls: which there are, dial, answer, hang up */
		0x0100, 0x0102, 0x0108,                 /* texts: send, "I have it", the service centre's number */
		0x0200, 0x0201,                         /* the card's state; the PIN its owner typed */
		0x0600, 0x0602, 0x0603, 0x0613, 0x0625, /* data: a context, all of them, the attach's, its settings, allowed */
		0x0700, 0x0701, 0x0702, 0x0710, 0x0748, /* registration, operator, data allowed, how 5G is used */
		0x0800, 0x0801,                         /* the radio: on or off, which it is */
		0x0900, 0x0a00,                         /* the signal; the microphone of a call */
		0x0d00, 0x0d02, 0x0d03,                 /* calls over IMS: dial, answer, hang up */
		0x0d07, 0x0d08, 0x0d0a, 0x0d39,         /* IMS: its settings, its context, a tone, its start */
		0x0d1b, 0x0d1d,                         /* texts over it */
	};
	uint32_t what;

	/* a question, as long as it says, with a number of the program's half and nothing where an answer has its error */
	if (n < 12 || n > S5400_USER_MOST || m[0] != S5400_RIL_ASKED || m[1] != 0 || (uint32_t)(m[4] | m[5] << 8) != n || m[10] != 0 || m[11] != 0 ||
	    s5400_ril_word(m + 6) < S5400_RIL_THEIRS) {
		return false;
	}
	what = (uint32_t)(m[2] | m[3] << 8);
	if (what == RIL_RADIO) {
		uint32_t to = n == 18 ? s5400_ril_word(m + 12) : 0;

		/* (the two bytes at the end are for an emergency call: not made here) */
		return m[n - 1] == 0 && m[n - 2] == 0 && (to == 1 || (to == 2 && may_radio));
	}
	for (size_t i = 0; i < sizeof(may) / sizeof(may[0]); i++) {
		if (may[i] == what) {
			return true;
		}
	}
	return false;
}

#endif /* HAKIOS_S5400_USER_H */
