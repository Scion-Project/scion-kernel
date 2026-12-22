// SPDX-License-Identifier: MIT-0
/*
 * Addresses taken out of a line of a radio's log before it is said or kept: every xx:xx:xx:xx:xx:xx in hexadecimal has its
 * digits replaced. What a chip's firmware prints on its own console is not ours to word, and it may name the phone. In
 * place, the line keeps its length. Plain C: tools/lga-wifi-test.sh.
 */
#ifndef _HAKIOS_MAC_SCRUB_H_
#define _HAKIOS_MAC_SCRUB_H_

#include <stdbool.h>

static inline bool
mac_scrub_hex(char c)
{
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* how many addresses there were */
static inline unsigned
mac_scrub(char *line)
{
	unsigned found = 0;

	for (char *p = line; *p != 0;) {
		unsigned n = 0;

		while (n < 17 && (n % 3 == 2 ? p[n] == ':' || p[n] == '-' : mac_scrub_hex(p[n]))) {
			n++;
		}
		if (n < 17) {
			p++;
			continue;
		}
		for (n = 0; n < 17; n++) {
			p[n] = n % 3 == 2 ? p[n] : 'x';
		}
		p += 17;
		found++;
	}
	return found;
}

#endif /* _HAKIOS_MAC_SCRUB_H_ */
