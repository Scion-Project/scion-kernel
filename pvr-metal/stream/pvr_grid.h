/* SPDX-License-Identifier: MIT-0 */
/*
 * Dispatches, made into the list of a compute job (hakios.pvr_cdm.h). Without a barrier between them any two may run at
 * the same time.
 */
#ifndef PVR_GRID_H
#define PVR_GRID_H

#include "hakios.pvr_cdm.h"
#include "hakios.pvr_user.h"
#include "pvr_bindings.h"
#include "pvr_pipeline.h"

/* what every list needs, written once */
struct pvr_grid_parts {
	uint32_t nothing;                       /* a shader that only ends */
	uint32_t flush_data, flush_code, flush_words;
	uint32_t fence_data, fence_code;
};
enum pvr_result pvr_grid_parts_make(struct pvr_grid_parts *parts, struct pvr_rooms *rooms, struct pvr_say *say);

/* a compute pipeline: does not change once it is made */
struct pvr_kernel {
	const struct pvr_shader *shader;
	uint32_t data, code, data_words, inputs;
	uint32_t loads, shared_code;            /* like the shader's, but for how many groups there are, which has a load of its own */
	uint32_t groups_at;                     /* ... into this register; PVR_SHAREDS_MOST: nobody asks */
};
/* the shader and the parts have to stay */
enum pvr_result pvr_kernel_make(struct pvr_kernel *kernel, const struct pvr_shader *shader, const struct pvr_grid_parts *parts,
    struct pvr_rooms *rooms, struct pvr_say *say);

struct pvr_grid {
	struct pvr_rooms *rooms;
	const struct pvr_grid_parts *parts;
	uint32_t *at, *piece;                   /* where the next block goes, and the start of the piece that is in */
	uint64_t list;                          /* the first piece */
	uint32_t scratch;                       /* pvr_scratch() of the hungriest shader */
	uint32_t flags;                         /* PVR_USER_GRID_: what the kernel has to know of the shaders */
	bool running;                           /* there was a dispatch since the last barrier */
};
void pvr_grid_begin(struct pvr_grid *grid, struct pvr_rooms *rooms, const struct pvr_grid_parts *parts);

/* the grid a dispatch is a part of, and where in it the part begins */
struct pvr_part {
	uint32_t groups[3], instances[3];
	uint32_t first_group[3], first_instance[3];
};

struct pvr_dispatch_state {
	const struct pvr_kernel *kernel;
	const struct pvr_bindings *bindings;
	uint32_t groups[3];
	uint64_t arguments;                     /* not 0: ->groups is there. The core reads that ahead: the same job cannot write it */
	uint32_t size[3];                       /* instances in a group */
	const struct pvr_part *part;            /* NULL: it is the whole grid */
	/* For shaders with program->group_bytes, PVR_CDM_GROUPS times `group_bytes` of memory. That is as much as the shader
	 * wants, or more; two dispatches with the same memory and no barrier between them have to have the same */
	uint64_t group_memory;
	uint32_t group_bytes;                   /* a multiple of 16 */
};
enum pvr_result pvr_grid_dispatch(struct pvr_grid *grid, const struct pvr_dispatch_state *state, struct pvr_say *say);
/* what comes behind it sees what was stored in front of it, but for ->arguments */
enum pvr_result pvr_grid_barrier(struct pvr_grid *grid, struct pvr_say *say);
enum pvr_result pvr_grid_end(struct pvr_grid *grid, struct pvr_user_job *job, struct pvr_say *say);

#endif /* PVR_GRID_H */
