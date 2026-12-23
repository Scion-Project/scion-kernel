/* SPDX-License-Identifier: MIT-0 */
/* Memory every pass of a device can have at the same time, made when the first one asks for it, and gone with the device. */
#ifndef PVR_COMMON_H
#define PVR_COMMON_H

#include <pthread.h>

#include "pvr_gpu.h"
#include "pvr_slots.h"

enum pvr_common_part {
	/* what instances have for themselves (hakios.pvr_scratch.h). The core gives each one that runs a part of it, whichever
	 * job it is from */
	PVR_COMMON_VERTICES, PVR_COMMON_FRAGMENTS, PVR_COMMON_GROUPS,
	/* zeros, where a shader has a buffer that nobody set: Metal says nothing about what it reads there, but a read of no
	 * memory at all would end the job */
	PVR_COMMON_NOTHING,
	PVR_COMMON_PARTS
};

struct pvr_common {
	pthread_mutex_t lock;
	struct pvr_gpu *gpu;
	struct mm_bo part[PVR_COMMON_PARTS];
	struct pvr_slot fetch;          /* the state of pvr_sampler_fetch */
};

void pvr_common_begin(struct pvr_common *common, struct pvr_gpu *gpu);
/* before the slots go */
void pvr_common_end(struct pvr_common *common, struct pvr_slots *slots);
/* where it is; 0, with the error set: no memory */
uint64_t pvr_common_part(struct pvr_common *common, enum pvr_common_part part);
/* the handle of the sampler texels are read with by their number; 0, with the error set: no memory */
uint32_t pvr_common_fetch(struct pvr_common *common, struct pvr_slots *slots);

#endif /* PVR_COMMON_H */
