/* SPDX-License-Identifier: MIT-0 */
/* The device: what lives as long as it does. */
#ifndef PVR_DEVICE_H
#define PVR_DEVICE_H

#include "mm_device.h"

#include "mesa/shader_cache.h"
#include "pvr_gpu.h"
#include "pvr_grid.h"
#include "pvr_shelf.h"
#include "pvr_slots.h"
#include "pvr_turns.h"
#include "support/bo_cache.h"

struct mm_device {
	struct pvr_gpu *gpu;
	struct pvr_turns turns;         /* of the passes: what they read is not used again before they are over */
	struct mm_bo_cache memory;      /* general memory of finished passes, for the next ones */
	struct pvr_slots states;        /* of textures and samplers */
	struct pvr_shelf shelf;         /* shaders and pipelines */
	struct pvr_grid_parts parts;    /* of every compute list, made with the first kernel */
	struct pvr_shelf_use parts_use;
	bool has_parts;
	struct mm_shader_cache cache;   /* compiled shaders on disk */
	unsigned compiles;
	pthread_mutex_t counts;
	struct mm_draw_stats drawn;     /* every ended pass's */
};

#endif /* PVR_DEVICE_H */
