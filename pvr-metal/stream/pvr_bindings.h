/* SPDX-License-Identifier: MIT-0 */
/*
 * What an encoder has set for one kind of shader, and the words a shader wants of it. A shader finds everything it was
 * given in the registers its instances share; the compiler says which of them is what (struct pvr_shared).
 */
#ifndef PVR_BINDINGS_H
#define PVR_BINDINGS_H

#include "pvr_program.h"

#define PVR_BUFFERS_MOST        32u     /* Metal's 31, and one for shaders of the driver's own */
#define PVR_TEXTURES_MOST       128u
#define PVR_SAMPLERS_MOST       16u

/* made once, when the texture is */
struct pvr_texture_words {
	uint32_t handle;                /* pvr_handle() of its eight words of state (state/pvr_image.h) */
	uint32_t size[4];               /* width, height, depth or how many layers, how many levels */
	uint32_t pack[2];               /* struct pvr_pixel_info's, and whether it is sRGB */
};

struct pvr_bindings {
	uint64_t buffer[PVR_BUFFERS_MOST];
	uint32_t buffer_bytes[PVR_BUFFERS_MOST];
	struct pvr_texture_words texture[PVR_TEXTURES_MOST];
	uint32_t sampler[PVR_SAMPLERS_MOST];    /* pvr_handle() of its four words (state/pvr_sampler.h) */
	uint32_t sampler_fetch;                 /* ... of pvr_sampler_fetch */
	float blend_color[4];
	/* Memory instances have for themselves: PVR71_SCRATCH_CLUSTER for each cluster (hakios.pvr_scratch.h). Vertices,
	 * fragments and groups run at the same time and need one each; all shaders of a kind can have the same */
	uint64_t scratch;
};

/* states are named by where they are in their heap (PVR_ROOM_STATES) */
uint32_t pvr_handle(uint64_t gpu);

/* what only a dispatch has */
struct pvr_grid_words {
	uint32_t groups[3], size[3];            /* groups: of the whole grid */
	uint32_t instances[3];                  /* ... too */
	uint32_t first_group[3], first_instance[3];
	uint64_t group_memory;
	uint32_t group_bytes;
};

/* program->shared_words of them. grid: NULL for vertices and fragments. tables: where the program's own are */
void pvr_shared_words(uint32_t *word, const struct pvr_program *program, uint64_t tables, const struct pvr_bindings *b,
    const struct pvr_grid_words *grid);

#endif /* PVR_BINDINGS_H */
