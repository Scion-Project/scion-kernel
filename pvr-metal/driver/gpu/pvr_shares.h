/* SPDX-License-Identifier: MIT-0 */
/*
 * Scratch is one piece of memory for all jobs (PVR_COMMON_VERTICES and the like), and the core gives an instance its share
 * by the number of the slot it runs in times the size its job was told. Two jobs that run at once and were told different
 * sizes would have shares on top of each other: FreeSilicon's Mesa driver saw wrong pictures and a GPU that stopped from
 * two draws like that (github.com/freesilicon/mesa, pull request 326). So every job is told the same size, the largest any
 * has asked for, and when that grows, nobody told the new one begins before all who were told the old one are through.
 */
#ifndef PVR_SHARES_H
#define PVR_SHARES_H

#include "hakios.pvr_user.h"

enum pvr_share_of { PVR_SHARE_VERTICES, PVR_SHARE_FRAGMENTS, PVR_SHARE_GROUPS, PVR_SHARES };

struct pvr_share {
	uint32_t each;                  /* what jobs are told: pvr_scratch()'s, or 0 before the first */
	uint64_t last;                  /* the newest job that has scratch, by its place in its queue */
	uint64_t old;                   /* ... and that was told another size */
};

/* the sizes in a job made everybody's, and the waits that needs added to those it has. over: the last job of each queue
 * that is through */
void pvr_shares_before(struct pvr_share share[PVR_SHARES], struct pvr_user_job *job, const uint64_t over[PVR_USER_QUEUES]);
/* the kernel took it; `place` is where it is in its queue */
void pvr_shares_behind(struct pvr_share share[PVR_SHARES], const struct pvr_user_job *job, uint64_t place);

#endif /* PVR_SHARES_H */
