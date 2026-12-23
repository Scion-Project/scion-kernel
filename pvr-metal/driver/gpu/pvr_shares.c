/* SPDX-License-Identifier: MIT-0 */
#include "pvr_shares.h"

/* one more job to wait for: the newer of two in the same queue is behind the other */
static void
pvr_waits_add(struct pvr_user_waits *waits, uint64_t job)
{
	for (unsigned i = 0; i < PVR_USER_WAITS; i++) {
		if (waits->job[i] == 0 || PVR_USER_JOB_QUEUE(waits->job[i]) == PVR_USER_JOB_QUEUE(job)) {
			waits->job[i] = waits->job[i] > job ? waits->job[i] : job;
			return;
		}
	}
}

static void
pvr_share_ask(struct pvr_share *share, uint32_t *each, uint32_t queue, uint64_t over, struct pvr_user_waits *waits)
{
	if (*each == 0) {
		return;
	}
	if (*each > share->each) {
		share->each = *each;
		share->old = share->last;
	}
	*each = share->each;
	if (share->old > over) {
		pvr_waits_add(waits, PVR_USER_JOB(queue, share->old));
	}
}

void
pvr_shares_before(struct pvr_share share[PVR_SHARES], struct pvr_user_job *job, const uint64_t over[PVR_USER_QUEUES])
{
	if (job->queue == PVR_USER_COMPUTE) {
		pvr_share_ask(&share[PVR_SHARE_GROUPS], &job->grid.scratch, job->queue, over[job->queue], &job->vertices);
		return;
	}
	pvr_share_ask(&share[PVR_SHARE_VERTICES], &job->pass.vertex_scratch, job->queue, over[job->queue], &job->vertices);
	pvr_share_ask(&share[PVR_SHARE_FRAGMENTS], &job->pass.fragment_scratch, job->queue, over[job->queue], &job->pixels);
}

void
pvr_shares_behind(struct pvr_share share[PVR_SHARES], const struct pvr_user_job *job, uint64_t place)
{
	if (job->queue == PVR_USER_COMPUTE) {
		share[PVR_SHARE_GROUPS].last = job->grid.scratch != 0 ? place : share[PVR_SHARE_GROUPS].last;
		return;
	}
	share[PVR_SHARE_VERTICES].last = job->pass.vertex_scratch != 0 ? place : share[PVR_SHARE_VERTICES].last;
	share[PVR_SHARE_FRAGMENTS].last = job->pass.fragment_scratch != 0 ? place : share[PVR_SHARE_FRAGMENTS].last;
}
