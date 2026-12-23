/* SPDX-License-Identifier: MIT-0 */
/*
 * A PowerVR core's firmware asked to let go of something: a context, what is kept of a picture's triangles, or a list of
 * pages. It remembers the addresses of all three between jobs, so their memory is not free because their jobs are done,
 * only when the firmware has said so here. Plain C with no kernel headers (tools/pvr_render_test.c).
 *
 * It says "busy" while a job with the thing is on its way. Then it is asked again, and how long is the caller's to
 * decide: nothing here gives up.
 *
 * Source: Google's dual MIT/GPL kernel module for this core (used under MIT, see NOTICE). Not run on a phone.
 */
#ifndef _HAKIOS_PVR_LET_GO_H_
#define _HAKIOS_PVR_LET_GO_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_fwif_71_render.h"
#include "hakios.pvr_kccb.h"

struct pvr_let_go {
	uint32_t slot;
	bool asked;
};

enum { PVR_LET_GO_NEVER = -1, PVR_LET_GO_LATER = 0, PVR_LET_GO_DONE = 1 };

/* what: a PVR71_CLEAN_ number, block: its offset in the reserved range. To be called until it says something else than
 * LATER, always for the same; the caller rings the firmware after each */
static inline int
pvr_let_go(struct pvr_let_go *g, const struct pvr_share_io *io, const struct pvr_share *s, uint32_t what, uint32_t block,
    void (*flush)(void *ctx))
{
	const uint32_t cmd[2] = { what, PVR71_VA_UNCACHED | block };
	int slot;

	if (g->asked) {
		const uint32_t answer = pvr_kccb_word(io, s, g->slot);
		if (answer == 0) {
			return PVR_LET_GO_LATER;
		}
		g->asked = false;
		if (answer != (PVR71_RTN_EXECUTED | PVR71_RTN_BUSY)) {
			return answer == PVR71_RTN_EXECUTED ? PVR_LET_GO_DONE : PVR_LET_GO_NEVER;
		}
	}
	slot = pvr_kccb_post(io, s, PVR71_CMD_CLEAN_UP, cmd, 2, 1, flush);
	if (slot < 0) {
		return slot == PVR_KCCB_FULL ? PVR_LET_GO_LATER : PVR_LET_GO_NEVER;
	}
	g->slot = (uint32_t)slot;
	g->asked = true;
	return PVR_LET_GO_LATER;
}

#endif /* _HAKIOS_PVR_LET_GO_H_ */
