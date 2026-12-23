/* SPDX-License-Identifier: MIT-0 */
/*
 * What a PowerVR core's firmware has to say: the ring from it to the kernel read, a message at a time. Plain C with
 * no kernel headers (tools/pvr_queue_test.c). The ring has 32 places; a kernel that does not read it stops the firmware
 * once they are taken. So it is read before work is sent, while anything is waited for, and on every interrupt.
 *
 * A message is copied out whole and its place given back before anybody acts on it, because acting on it can mean
 * switching the core off. Having taken a message says nothing about what it asked for.
 */
#ifndef _HAKIOS_PVR_FWMSG_H_
#define _HAKIOS_PVR_FWMSG_H_

#include <stdint.h>
#include "hakios.pvr_fwif_71_job.h"
#include "hakios.pvr_kccb.h"

struct pvr_fwmsg {
	uint32_t word[PVR71_SZ_FWCCB_CMD / 4];
};

/* 1 with a message, 0: there is none, -1: the ring's own words make no sense, and nothing was read */
static inline int
pvr_fwmsg_take(const struct pvr_share_io *io, const struct pvr_share *s, struct pvr_fwmsg *m, void (*flush)(void *ctx))
{
	uint32_t wr, rd;

	if (pvr_ccb_indexes(io, s->fwccb_ctl, PVR71_FWCCB_LOG2, &wr, &rd) != 0) {
		return -1;
	}
	if (wr == rd) {
		return 0;
	}
	flush(io->ctx);                 /* the index before what it says is there */
	for (uint32_t i = 0; i < PVR71_SZ_FWCCB_CMD / 4; i++) {
		m->word[i] = io->rd32(io->ctx, s->fwccb + rd * PVR71_SZ_FWCCB_CMD + i * 4u);
	}
	flush(io->ctx);                 /* all of it read before the place is the firmware's again */
	io->wr32(io->ctx, s->fwccb_ctl + PVR71_CCB_READ, (rd + 1) & ((1u << PVR71_FWCCB_LOG2) - 1));
	flush(io->ctx);
	return 1;
}

static inline uint32_t
pvr_fwmsg_field(const struct pvr_fwmsg *m, uint32_t off)
{
	return m->word[off / 4];
}

/* why a context was reset, for the log: the ones a kernel can meet here */
static inline const char *
pvr_fwmsg_reason(uint32_t reason)
{
	switch (reason) {
	case 1: return "it hung";
	case 2: return "another one hung";
	case 3: return "it ran too long";
	case 4: return "another one ran too long";
	case 5: return "it was in the way";
	case 12: return "the firmware's watchdog";
	case 13: return "a page fault of the firmware's";
	case 14: return "an error of the firmware's";
	case 24: return "a page fault";
	case 25: return "a hang";
	default: return "a reason not known here";
	}
}

/* the context whose own job a reset is because of; 0: nobody's, or no reset */
static inline uint32_t
pvr_fwmsg_culprit(const struct pvr_fwmsg *m)
{
	const uint32_t reason = pvr_fwmsg_field(m, PVR71_MR_REASON);

	return pvr_fwmsg_field(m, PVR71_CMD_TYPE) == PVR71_MSG_RESET && (reason == 1 || reason == 3 || reason == 24 || reason == 25) ?
	    pvr_fwmsg_field(m, PVR71_MR_CONTEXT) : 0;
}

#endif /* _HAKIOS_PVR_FWMSG_H_ */
