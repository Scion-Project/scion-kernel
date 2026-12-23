/* SPDX-License-Identifier: MIT-0 */
#include "pvr_submit.h"

#define PVR_PLACE_BITS  32u     /* of each queue's place in a number */

/* pictures in the high half, compute in the low one */
static uint64_t
pvr_submit_number(const uint64_t last[PVR_USER_QUEUES])
{
	return last[PVR_USER_PICTURES] << PVR_PLACE_BITS | (last[PVR_USER_COMPUTE] & UINT32_MAX);
}

/* the place whose low bits these are: no job is waited for that is four thousand million behind the last one */
static uint64_t
pvr_submit_place(uint64_t last, uint32_t low)
{
	return last - (uint32_t)((uint32_t)last - low);
}

bool
pvr_submit(void *impl, uint64_t address, uint64_t none, uint64_t *number)
{
	struct pvr_work *work = (struct pvr_work *)(uintptr_t)address;
	struct pvr_gpu *gpu = impl;
	uint64_t over[PVR_USER_QUEUES], last[PVR_USER_QUEUES];
	bool taken = true;

	(void)none;
	if (work == NULL) {
		pvr_hazards_last(&gpu->hazards, last);
		*number = pvr_submit_number(last);
		return true;
	}
	if (gpu->ops->surfaces_before != NULL) {
		gpu->ops->surfaces_before(impl, &work->uses);
	}
	for (unsigned queue = 0; queue < PVR_USER_QUEUES; queue++) {
		over[queue] = gpu->ops->over(impl, (enum pvr_user_queue)queue);
	}
	work->failures = gpu->ops->failures(impl);
	pvr_hazards_before(&gpu->hazards, work, over);
	taken = gpu->ops->kick(impl, &work->job);
	pvr_hazards_behind(&gpu->hazards, work, taken ? work->job.number : 0, last);
	if (taken && gpu->ops->surfaces_behind != NULL) {
		gpu->ops->surfaces_behind(impl, &work->uses, work->job.number);
	}
	*number = pvr_submit_number(last);
	return taken;
}

int
pvr_submit_wait(void *impl, uint64_t number, uint64_t ns)
{
	const uint32_t low[PVR_USER_QUEUES] = { [PVR_USER_PICTURES] = (uint32_t)(number >> PVR_PLACE_BITS), [PVR_USER_COMPUTE] = (uint32_t)number };
	struct pvr_gpu *gpu = impl;
	uint64_t last[PVR_USER_QUEUES];

	pvr_hazards_last(&gpu->hazards, last);
	for (unsigned queue = 0; queue < PVR_USER_QUEUES; queue++) {
		const uint64_t place = pvr_submit_place(last[queue], low[queue]);
		uint32_t state;

		if (gpu->ops->over(impl, (enum pvr_user_queue)queue) >= place) {
			continue;
		}
		if (!gpu->ops->wait(impl, PVR_USER_JOB(queue, place), ns, &state)) {
			return -1;
		}
		if (state == PVR_USER_NOT_YET) {
			return 1;
		}
	}
	return 0;
}

bool
pvr_submit_failed(struct pvr_gpu *gpu, const struct pvr_work *work)
{
	uint32_t state;

	/* none has since this one was submitted: no call into the kernel */
	if (work->job.number == 0 || gpu->ops->failures(gpu->gpu.impl) == work->failures) {
		return false;
	}
	return !gpu->ops->wait(gpu->gpu.impl, work->job.number, 0, &state) || state == PVR_USER_FAILED;
}
