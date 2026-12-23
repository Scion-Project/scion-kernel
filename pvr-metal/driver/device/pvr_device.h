/* SPDX-License-Identifier: MIT-0 */
/* The device: what lives as long as it does. */
#ifndef PVR_DEVICE_H
#define PVR_DEVICE_H

#include "mm_device.h"

#include "mesa/shader_cache.h"
#include "pvr_gpu.h"
#include "pvr_slots.h"
#include "support/bo_cache.h"

struct mm_device {
	struct pvr_gpu *gpu;
	struct mm_bo_cache memory;      /* general memory of finished passes, for the next ones */
	struct pvr_slots states;        /* of textures and samplers */
	struct mm_shader_cache cache;   /* compiled shaders on disk */
	unsigned compiles;
};

#endif /* PVR_DEVICE_H */
