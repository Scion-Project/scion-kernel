/* SPDX-License-Identifier: MIT-0 */
/* The device: what lives as long as it does. */
#ifndef PVR_DEVICE_H
#define PVR_DEVICE_H

#include "mm_device.h"

#include "mesa/shader_cache.h"
#include "pvr_blocks.h"
#include "pvr_common.h"
#include "pvr_gpu.h"
#include "pvr_grid.h"
#include "pvr_shelf.h"
#include "pvr_slots.h"
#include "pvr_starts.h"
#include "pvr_turns.h"
#include "support/bo_cache.h"

struct mm_device {
	struct pvr_gpu *gpu;
	struct pvr_turns turns;         /* of the passes: what they read is not used again before they are over */
	struct pvr_blocks blocks;       /* what passes are written into, */
	struct mm_bo_cache memory;      /* ... and large memory of finished ones, for the next: targets without any, groups */
	struct pvr_common common;
	struct pvr_slots states;        /* of textures and samplers */
	struct pvr_shelf shelf;         /* shaders and pipelines */
	struct pvr_grid_parts parts;    /* of every compute list, made with the first kernel */
	struct pvr_shelf_use parts_use;
	bool has_parts;
	struct pvr_starts starts;       /* shaders of the start of a tile */
	struct mm_shader_cache cache;   /* compiled shaders on disk */
	unsigned compiles;
	pthread_mutex_t counts;         /* of these two */
	struct mm_draw_stats drawn;     /* every ended pass's */
	struct mm_pass *passes;         /* that are nobody's now */
};

/* Metal's number of samples a pixel (0 is one, too) as a power of two. False: not one a pass or a pipeline can have. With
 * MM_MSAA=1 there is 4, the one number the shared layer makes textures of; the core would have 2 and 8 as well */
bool pvr_device_samples(uint32_t count, uint8_t *log2);

#endif /* PVR_DEVICE_H */
