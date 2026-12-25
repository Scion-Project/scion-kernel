/* SPDX-License-Identifier: MIT-0 */
/*
 * What a job has to wait for. Metal's passes see what the ones before them wrote; the core runs vertices, pixels and
 * compute jobs at the same time, and only the pixels of pictures, and compute jobs, are finished in their order. So the
 * memory each job reads and writes is compared with that of the jobs before it which are not through yet, and it waits
 * for the newest one of each queue that is in its way: that one is behind all earlier ones.
 */
#ifndef PVR_HAZARDS_H
#define PVR_HAZARDS_H

#include <pthread.h>

#include "hakios.pvr_user.h"
#include "mm_gpu.h"
#include "pvr_shares.h"

#define PVR_HAZARDS_JOBS          16u     /* of each queue are remembered; an older one that is not through is in everybody's way */
#define PVR_HAZARDS_RANGES        48u     /* of each job; one that uses more is in everybody's way too */

struct pvr_ranges {
	const struct mm_range *range;
	unsigned n;
	bool all;                       /* not known: anything */
};

/* what a pass gives to be submitted: the job is first, for whoever wants no more than that */
struct pvr_work {
	struct pvr_user_job job;
	struct pvr_user_job *before;    /* jobs that go first, each of them with the same ->uses, so one behind the other: */
	unsigned n_before;              /* ... a compute pass in parts (pass/pvr_pass_parts.h) */
	struct pvr_ranges uses;         /* all it reads and writes */
	struct pvr_ranges early;        /* of a picture: what its vertices do */
	uint64_t failures;              /* how many jobs had failed before this one was submitted */
};

struct pvr_past {
	uint64_t place;                 /* in its queue; 0: none */
	bool all;
	unsigned n;
	struct { uint64_t from, to; bool written; } range[PVR_HAZARDS_RANGES];
};

struct pvr_hazards {
	pthread_mutex_t lock;
	struct pvr_past past[PVR_USER_QUEUES][PVR_HAZARDS_JOBS];  /* job n is at n % PVR_HAZARDS_JOBS */
	uint64_t last[PVR_USER_QUEUES];
	struct pvr_share share[PVR_SHARES];
};

void pvr_hazards_begin(struct pvr_hazards *hazards);
void pvr_hazards_end(struct pvr_hazards *hazards);
/* Before a job goes to the kernel: what it waits for is put into it, and how much scratch it gives an instance. over: the
 * last job of each queue that is through. Until pvr_hazards_behind() no other job can be submitted */
void pvr_hazards_before(struct pvr_hazards *hazards, struct pvr_work *work, const uint64_t over[PVR_USER_QUEUES]);
/* ... and when it has its number; 0: the kernel did not take it. last: the newest job of each queue then */
void pvr_hazards_behind(struct pvr_hazards *hazards, const struct pvr_work *work, uint64_t number, uint64_t last[PVR_USER_QUEUES]);
void pvr_hazards_last(struct pvr_hazards *hazards, uint64_t last[PVR_USER_QUEUES]);

#endif /* PVR_HAZARDS_H */
