// SPDX-License-Identifier: MIT-0
/*
 * hakios.s5400_gnss.c: the GPS chip's firmware handed over: the phone's own kepler.bin into the part of the shared memory that
 * is the GPS chip's, then the questions of hakios.s5400_gnss.h, one after the other, until the modem says that it runs. After
 * that the chip talks for itself, over its own SPI (drivers/gnss/kepler). Anew after each start of the modem. Nothing here
 * says where the phone is: no message of this channel has it.
 */
#include <kern/thread.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.s5400_gnss.h"
#include "hakios.s5400_internal.h"

static struct s5400_gnss gnss;
static enum { NOT, ASK, WAIT, OVER } now_is;
static uint64_t began, asked;

void
s5400_gnss_start(void)
{
	now_is = NOT;
	if (!s5400.plan.gnss) {
		return;
	}
	memcpy(s5400.shared + S5400_GNSS, s5400.files.gnss, s5400.files.gnss_size);
	s5400_sync();
	gnss = (struct s5400_gnss){ .image = s5400.files.gnss_size };
	began = s5400_ms();
	asked = 0;
	now_is = ASK;
}

static void
over(const char *why)
{
	now_is = OVER;
	if (why == NULL) {
		say("s5400: THE GPS CHIP RUNS%s, after %llu ms (started %u times before)\n", gnss.ran ? " already" : ", with the phone's own firmware",
		    s5400_ms() - began, gnss.count);
	} else {
		say("s5400: the GPS chip has no firmware: %s (question %u)\n", why, gnss.at);
	}
}

void
s5400_gnss_answered(const uint8_t *data, uint32_t n)
{
	const char *why;

	if (now_is == OVER && n > 0 && data[0] == S5400_GNSS_FAULT) {
		say("s5400: the GPS chip has crashed; it is not started again in this run\n");
	}
	if (now_is != WAIT) {
		return;
	}
	switch (s5400_gnss_heard(&gnss, data, n, &why)) {
	case S5400_GNSS_FAILED:
		over(why);
		break;
	case S5400_GNSS_SAME:
		now_is = ASK;                           /* (`asked` stays: it is asked again after a while) */
		break;
	case S5400_GNSS_NEXT:
		if (gnss.at == S5400_G_DONE) {
			over(NULL);
		} else {
			asked = 0;
			now_is = ASK;
		}
		break;
	}
}

void
s5400_gnss_goes_on(uint64_t now)
{
	uint8_t message[S5400_GNSS_MESSAGE];

	if (now_is == WAIT && now - asked >= S5400_GNSS_ANSWER_MS) {
		if (gnss.at != S5400_G_COUNT) {
			over("the modem does not answer");
			return;
		}
		now_is = ASK;
	}
	if (now_is == ASK && gnss.at == S5400_G_COUNT && now - began >= S5400_GNSS_FOR_MS) {
		over("the modem is not ready for it");
		return;
	}
	if (now_is == ASK && (asked == 0 || now - asked >= S5400_GNSS_AGAIN_MS) &&
	    s5400_send(S5400_CH_GNSS, message, s5400_gnss_say(&gnss, message))) {
		asked = now;
		now_is = WAIT;
	}
}
