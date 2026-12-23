/*
 * SPDX-License-Identifier: MIT-0
 * receiver_made_up.c: scion-gnssd -T, a test without the chip or the sky, asked for on the command line and never fallen
 * back to: the receiver's part played with made-up epochs, one a second, through the same NMEA path as a real one.
 */
#include "nmea_receiver.h"
#include "provider.h"
#include "receiver.h"

#include <string.h>
#include <time.h>

#define TEST_LAT 0.5                    /* the Gulf of Guinea, nowhere a phone is */
#define TEST_LON 0.5

static struct nmea_receiver nmea;

static void
one_epoch(const struct timespec *ts)
{
	char buf[400], *line, *save;

	if (nf_test_epoch((int64_t)ts->tv_sec * 1000 + ts->tv_nsec / 1000000, TEST_LAT, TEST_LON, buf, sizeof(buf)) == 0) return;
	for (line = strtok_r(buf, "\r\n", &save); line != NULL; line = strtok_r(NULL, "\r\n", &save)) nr_sentence(&nmea, line);
}

void
receiver_made_up(void)
{
	const struct nf_state *nf = &nmea.nf;
	unsigned since_log = 0;
	struct timespec ts;

	while (!provider_leaving()) {
		bool wanted = provider_wants(), searching = provider_rx() == RX_SEARCHING;

		clock_gettime(CLOCK_REALTIME, &ts);
		if (wanted && !searching) {
			nr_reset(&nmea);
			provider_say("receiver (test): made-up fixes at the test point");
			provider_set_rx(RX_SEARCHING);
		} else if (!wanted && searching) {
			provider_say("receiver (test): stopped (%u epochs, %u with a fix)", nf->epochs, nf->fixes);
			provider_set_rx(RX_OFF);
		} else if (searching) {
			one_epoch(&ts);
		}
		if (++since_log >= 60) {
			since_log = 0;
			provider_say("receiver %s (test): epochs %u, fixes %u", provider_rx_name(), nf->epochs, nf->fixes);
		}
		provider_sleep((unsigned)(1000 - ts.tv_nsec / 1000000));
	}
	provider_say("exit (test: %u epochs, %u with a fix)", nf->epochs, nf->fixes);
}
