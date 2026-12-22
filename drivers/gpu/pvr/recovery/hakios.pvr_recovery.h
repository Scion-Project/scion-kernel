/* SPDX-License-Identifier: MIT-0 */
/*
 * What to do when a PowerVR core or its firmware has trouble. Plain C with no kernel headers: it is told what happened
 * and answers what to do next; it does nothing itself (tools/pvr_queue_test.c).
 *
 *   UP          work may be sent
 *   MENDING     the firmware reset the hardware by itself after a job hung or faulted. Nothing new is sent, the
 *               core is left alone, and then the firmware has to answer a health check
 *   RESTARTING  the firmware itself is what failed: stopped, the core off and on, started again, all queues new
 *   LOST        that did not help either: the GPU stays off until the phone restarts. No second try
 *
 * Two mends within ten seconds are a restart, and so is one that did not end with a healthy firmware: a job that hangs
 * the GPU each time must not keep it in a circle. `generation` goes up with every restart and `mends` with every mend:
 * who waits for a job remembers both, and gives up when one has changed.
 */
#ifndef _HAKIOS_PVR_RECOVERY_H_
#define _HAKIOS_PVR_RECOVERY_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.pvr_fwif_71_job.h"
#include "hakios.pvr_fwmsg.h"

#define PVR_MEND_AGAIN_MS       10000u

enum pvr_health { PVR_DOWN, PVR_UP, PVR_MENDING, PVR_RESTARTING, PVR_LOST };

enum pvr_action {
	PVR_DO_NOTHING,
	PVR_DO_MEND_ONE,        /* kill the queue in `context`, then check the firmware's health and say how it went */
	PVR_DO_MEND_ALL,        /* ... every queue */
	PVR_DO_RESTART,         /* kill every queue, restart the firmware and say how it went */
	PVR_DO_GIVE_UP,         /* kill every queue; nothing more is sent */
};

struct pvr_recovery {
	enum pvr_health health;
	uint32_t generation, mends;
	uint32_t context;               /* PVR_DO_MEND_ONE: the queue's id */
	uint64_t mended_ms;             /* when the last mend began */
	bool mended;                    /* there was one in this generation */
};

static inline bool
pvr_recovery_may_send(const struct pvr_recovery *r)
{
	return r->health == PVR_UP;
}

/* the firmware runs and answered: the first time, or after a restart */
static inline void
pvr_recovery_up(struct pvr_recovery *r)
{
	r->health = PVR_UP;
	r->generation++;
	r->mended = false;
}

static inline enum pvr_action
pvr_recovery_restart(struct pvr_recovery *r)
{
	if (r->health == PVR_LOST || r->health == PVR_DOWN) {
		return PVR_DO_NOTHING;
	}
	if (r->health == PVR_RESTARTING) {
		return PVR_DO_NOTHING;          /* already on it: its end says whether it worked */
	}
	r->health = PVR_RESTARTING;
	return PVR_DO_RESTART;
}

static inline enum pvr_action
pvr_recovery_mend(struct pvr_recovery *r, bool everyone, uint32_t context, uint64_t now_ms)
{
	if (r->health == PVR_MENDING) {         /* another context caught in the same reset */
		r->context = context;
		return everyone ? PVR_DO_MEND_ALL : PVR_DO_MEND_ONE;
	}
	if (r->health != PVR_UP) {
		return PVR_DO_NOTHING;
	}
	if (r->mended && now_ms - r->mended_ms < PVR_MEND_AGAIN_MS) {
		return pvr_recovery_restart(r);
	}
	r->health = PVR_MENDING;
	r->mends++;
	r->mended = true;
	r->mended_ms = now_ms;
	r->context = context;
	return everyone ? PVR_DO_MEND_ALL : PVR_DO_MEND_ONE;
}

/* a message from the firmware. One this does not know, or that asks for something not built, ends in a restart: the
 * firmware waits for an answer nobody here can give */
static inline enum pvr_action
pvr_recovery_message(struct pvr_recovery *r, const struct pvr_fwmsg *m, uint64_t now_ms)
{
	switch (pvr_fwmsg_field(m, PVR71_CMD_TYPE)) {
	case PVR71_MSG_STATS:
	case PVR71_MSG_DUMP:            /* it wants its state written down: the caller says it in the log */
		return PVR_DO_NOTHING;
	case PVR71_MSG_RESET:
		return pvr_recovery_mend(r, (pvr_fwmsg_field(m, PVR71_MR_FLAGS) & PVR71_MR_EVERYONE) != 0,
		           pvr_fwmsg_field(m, PVR71_MR_CONTEXT), now_ms);
	default:
		return pvr_recovery_restart(r);
	}
}

/* the health check after a mend. The state is the firmware's own word (PVR71_SD_STATE) */
static inline enum pvr_action
pvr_recovery_mended(struct pvr_recovery *r, bool answered, uint32_t state)
{
	if (r->health != PVR_MENDING) {
		return PVR_DO_NOTHING;
	}
	if (!answered || (state & PVR71_STATE_BAD) != 0) {
		return pvr_recovery_restart(r);
	}
	r->health = PVR_UP;
	return PVR_DO_NOTHING;
}

static inline enum pvr_action
pvr_recovery_restarted(struct pvr_recovery *r, bool healthy)
{
	if (r->health != PVR_RESTARTING) {
		return PVR_DO_NOTHING;
	}
	if (!healthy) {
		r->health = PVR_LOST;
		return PVR_DO_GIVE_UP;
	}
	pvr_recovery_up(r);
	return PVR_DO_NOTHING;
}

#endif /* _HAKIOS_PVR_RECOVERY_H_ */
