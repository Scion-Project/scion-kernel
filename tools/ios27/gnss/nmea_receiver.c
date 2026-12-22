/* SPDX-License-Identifier: MIT-0 */
/* nmea_receiver.c: nmea_receiver.h says what this is. */
#include "nmea_receiver.h"
#include "provider.h"

#define LEAP_SECONDS 18                 /* GPS - UTC since 2017 */

void
nr_reset(struct nmea_receiver *n)
{
	gr_reset(&n->rep);
	nf_reset(&n->nf);
}

void
nr_sentence(struct nmea_receiver *n, const char *s)
{
	struct nf_epoch e;
	struct gw_fix f;

	(void)gr_nmea(&n->rep, s);
	if (nf_feed(&n->nf, s, &e) == 1 && nf_to_fix(&e, LEAP_SECONDS, provider_now_ns(), &f)) provider_fix(&f);
}
