/* SPDX-License-Identifier: MIT-0 */
/* Pipelines and kernels as the shared layer holds them (native-metal's mm_pipeline.h), and what a pass reads of them. */
#ifndef PVR_PIPELINE_OBJECT_H
#define PVR_PIPELINE_OBJECT_H

#include "mm_pipeline.h"

#include "pvr_compile.h"
#include "pvr_grid.h"
#include "pvr_pipeline.h"
#include "pvr_shelf.h"

#define PVR_SLOTS_MOST          4u      /* vertex buffers: struct mm_pipeline_desc.buffer_stride */

/* what a draw or a dispatch has to give one shader, so that a pass looks at nothing else. Bit n: Metal's buffer, texture
 * or sampler n */
struct pvr_wants {
	uint32_t buffers, textures, samplers;
	uint32_t written_buffers, written_textures;
	uint32_t slots;                         /* those of ->buffers that are vertex buffers */
	bool blend_color, scratch;
	const uint32_t *constant_bytes;         /* of the facts */
};

struct mm_pipeline {
	struct mm_device *device;
	struct pvr_compiled vertex, fragment;
	struct pvr_shader vertex_shader, fragment_shader;
	struct pvr_pipeline pipeline;
	struct pvr_shelf_use use;
	struct pvr_wants vertex_wants, fragment_wants;
	uint8_t slots;                          /* vertex buffers, */
	uint8_t slot_at[PVR_SLOTS_MOST];        /* ... which of the shader's buffers each one is for it, */
	uint32_t slot_stride[PVR_SLOTS_MOST];   /* ... how far apart two vertices are in it, */
	uint32_t slot_bytes[PVR_SLOTS_MOST];    /* ... and how much of one is read */
	/* a pass has to have the same (a pixel's storage is laid out by them) */
	uint16_t formats[MM_MAX_COLORS];
	uint8_t at[MM_MAX_COLORS];              /* the first word of each in that storage */
	uint16_t depth_format, stencil_format;
	uint8_t samples_log2;
};

struct mm_kernel {
	struct mm_device *device;
	struct pvr_compiled compiled;
	struct pvr_shader shader;
	struct pvr_kernel kernel;
	struct pvr_wants wants;
	struct pvr_shelf_use use;
};

/* what is written of a program as a whole into one piece of memory, at most */
uint32_t pvr_program_least(const struct pvr_program *program);
/* a shader's words moved to the device's shelf, which is open. False: the error is set */
bool pvr_shader_shelve(struct mm_device *dev, struct pvr_shader *shader, struct pvr_program *program, struct pvr_shelf_use *use,
    const char *name);

/* the shader is where the core runs it */
void pvr_wants_take(struct pvr_wants *wants, const struct pvr_compiled *compiled);

#endif /* PVR_PIPELINE_OBJECT_H */
