// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_pdp.c: cp_if=1: the S9's end of the network interface pdp_ip0: whose it is, and its packets into the CP's data
 * ring. The interface itself is every modem's (hakios.cell_pdp.c); what comes down goes to it from hakios.shannon_data.c.
 * Part of the Galaxy S9's modem driver; hakios.shannon.c's head comment says what it does and why.
 */
#include <mach/mach_types.h>
#include <sys/systm.h>
#include <net/kpi_interface.h>
#include "hakios.shannon_internal.h"

/* cp_if=1: one packet of pdp_ip0's into the data ring of context DATA_CID */
static bool
pdp_send(const uint8_t *packet, uint32_t n)
{
	if (!ring_send(RING_DATA, packet, n, true, (CH_PDP0 + DATA_CID - 1u) << 16)) {
		return false;
	}
	cp.data_up++;
	cp.data_up_bytes += n;
	return true;
}

struct cell_pdp pdp = { .who = "cp", .budget_arg = "cp_if_kb", .context = 1,       /* (cp_cid=: set at the start, hakios.shannon.c) */ .send = pdp_send };
