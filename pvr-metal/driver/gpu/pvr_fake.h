/* SPDX-License-Identifier: MIT-0 */
/*
 * A GPU of the process's own memory, for tests: it gives addresses as the kernel's service does, takes jobs and says they
 * are done. What a job was is kept for the test to look at, and a test can have each one run (pvr_fake.run).
 */
#ifndef PVR_FAKE_H
#define PVR_FAKE_H

#include <pthread.h>

#include "pvr_gpu.h"

#define PVR_FAKE_JOBS   64u     /* the last ones are kept */

struct pvr_fake_memory;

struct pvr_fake {
	struct pvr_gpu gpu;
	pthread_mutex_t lock;
	struct pvr_fake_memory *memory[PVR_USER_HEAPS];  /* what there is, by address */
	struct mm_gpu_stats stats;
	uint64_t last[PVR_USER_QUEUES], over[PVR_USER_QUEUES];
	bool slow;                                       /* a job is through when somebody has waited for it, and not at once */
	uint64_t failed, failures;                       /* a number in struct pvr_user_job: this one fails. 0: none does */
	struct pvr_user_job job[PVR_FAKE_JOBS];          /* job n is at n % PVR_FAKE_JOBS, n from 0 on */
	unsigned jobs;
	void (*run)(struct pvr_fake *fake, const struct pvr_user_job *job, void *context);
	void *context;
	uint32_t surface;                                /* the ID of the last IOSurface it was told of */
	uint64_t memory_most;                            /* bytes; more is refused. 0: no limit */
};

struct pvr_fake *pvr_fake_new(void);
/* The process's address for one of the GPU's, or NULL: nothing is there, or not `bytes` of it. A test's "page fault" */
void *pvr_fake_at(struct pvr_fake *fake, uint64_t gpu, uint64_t bytes);
/* ... and how many bytes there are from that address to the end of its piece of memory; 0: nothing is there */
uint64_t pvr_fake_room(struct pvr_fake *fake, uint64_t gpu);
unsigned pvr_fake_live(struct pvr_fake *fake, enum pvr_user_heap heap);

#endif /* PVR_FAKE_H */
