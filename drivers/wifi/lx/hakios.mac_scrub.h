// SPDX-License-Identifier: MIT-0
/*
 * Addresses taken out of a line of a radio's log before it is said or kept: every xx:xx:xx:xx:xx:xx in hexadecimal has its
 * digits replaced, and so has a run of exactly twelve digits. What a chip's firmware prints on its own console is not ours to
 * word, and it may name the phone. In place, the line keeps its length. Plain C: tools/lga-wifi-test.sh.
 */
#ifndef _HAKIOS_MAC_SCRUB_H_
#define _HAKIOS_MAC_SCRUB_H_

#include <stdbool.h>
#include <stddef.h>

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
		if (n == 17) {
			for (n = 0; n < 17; n++) {
				p[n] = n % 3 == 2 ? p[n] : 'x';
			}
			p += 17;
			found++;
			continue;
		}
		if (p != line && mac_scrub_hex(p[-1])) {
			p++;                    /* (inside a run already looked at) */
			continue;
		}
		for (n = 0; mac_scrub_hex(p[n]); n++) {
		}
		if (n != 12) {
			p++;
			continue;
		}
		while (n > 0) {
			p[--n] = 'x';
		}
		p += 12;
		found++;
	}
	return found;
}

/*
 * A line copied into `to` (room bytes) without the addresses in it. One that does not fit is cut at a space, with the whole
 * word the cut fell into left out: half an address would not be known for one.
 */
static inline void
mac_scrub_copy(char *to, size_t room, const char *from)
{
	size_t n = 0;

	if (room < 2) {
		if (room == 1) {
			to[0] = 0;
		}
		return;
	}
	while (from[n] != 0 && n < room - 1) {
		to[n] = from[n];
		n++;
	}
	if (from[n] != 0) {
		while (n > 0 && to[n - 1] != ' ') {
			n--;
		}
		to[n > 0 ? n - 1 : 0] = '\n';
		n = n > 0 ? n : 1;
	}
	to[n] = 0;
	(void)mac_scrub(to);
}

#endif /* _HAKIOS_MAC_SCRUB_H_ */
