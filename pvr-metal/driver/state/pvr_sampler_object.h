/* SPDX-License-Identifier: MIT-0 */
#ifndef PVR_SAMPLER_OBJECT_H
#define PVR_SAMPLER_OBJECT_H

#include "pvr_slots.h"

struct mm_sampler {
	struct mm_device *device;
	struct pvr_slot state;
	uint32_t words[8];              /* as mm_sampler_pack() made them */
	uint32_t handle;
};

#endif /* PVR_SAMPLER_OBJECT_H */
