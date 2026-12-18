/* SPDX-License-Identifier: MIT-0 */
/*
 * Which of the Galaxy S9 sensor hub's log records reach the console (iOS 27), as plain C tested on the host
 * (tools/ssp-logmask-test.sh). hakios.ssp.c goes through it; copied into the fork as bsd/dev/hakios.ssp_logmask.h.
 *
 * The hub's log (RPCs 0x19/0x1A) carries its own text and, once the GNSS engine is in use, the engine's: with its
 * log to the host on, that includes NMEA sentences (ONCHIP_NMEA) and other records that can hold a position. The
 * console goes to whatever machine is on USB and into its logs, so once a program has sent the engine anything
 * through /dev/hakios-gnss in this boot (the kernel's own state probe does not count) the text stays off the
 * console until the next boot: one line says how many records were held back, at the first and then every
 * SLM_EVERY. The records still reach /dev/hakios-gnss's reader, which decides what to keep (tools/ios27/gnss).
 *
 *   shub_logtext=1  print every record as before (bring-up on a desk, never with sky)
 *   0, or none:     the rule above
 *
 * Nothing here talks to hardware, takes a lock or allocates; the caller owns the state.
 */
#ifndef HAKIOS_SSP_LOGMASK_H
#define HAKIOS_SSP_LOGMASK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SLM_EVERY       256u

struct shub_logmask {
	bool gnss_used;         /* a program has sent the engine something this boot */
	bool print_all;         /* shub_logtext=1 */
	uint32_t held;          /* records not printed */
};

/* a program sent the GNSS engine a request through /dev/hakios-gnss */
static inline void
shub_logmask_gnss_used(struct shub_logmask *m)
{
	m->gnss_used = true;
}

/*
 * One hub log record (n bytes at d): 1 with out[] holding the line to print (printable ASCII, the rest '.'), 0 with
 * nothing to print. out must hold at least 2 bytes.
 */
static inline int
shub_logmask_line(struct shub_logmask *m, const uint8_t *d, uint16_t n, char *out, size_t outsz)
{
	size_t k = 0;
	uint32_t h;
	char num[11];
	size_t j = 0;
	static const char tail[] = " hub log records not printed: GNSS in use (shub_logtext=1 prints them)";

	if (m->gnss_used && !m->print_all) {
		h = ++m->held;
		if (h != 1u && h % SLM_EVERY != 0u) {
			return 0;
		}
		do {
			num[j++] = (char)('0' + h % 10u);
			h /= 10u;
		} while (h != 0u && j < sizeof(num));
		while (j > 0 && k + 1 < outsz) {
			out[k++] = num[--j];
		}
		for (size_t i = 0; tail[i] != 0 && k + 1 < outsz; i++) {
			out[k++] = tail[i];
		}
		out[k] = 0;
		return 1;
	}
	for (uint16_t i = 0; i < n && k + 1 < outsz; i++) {
		out[k++] = d[i] >= 0x20 && d[i] < 0x7f ? (char)d[i] : '.';
	}
	out[k] = 0;
	return 1;
}

#endif /* HAKIOS_SSP_LOGMASK_H */
