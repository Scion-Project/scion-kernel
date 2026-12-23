/* SPDX-License-Identifier: MIT-0 */
/*
 * Shaders in NIR, Mesa's form for them, made into programs for a PowerVR 71.x core. tools/mesa/air makes NIR of Apple's
 * shaders.
 */
#ifndef PVR_NIR_H
#define PVR_NIR_H

#include "pvr_graphics.h"
#include "pvr_ir.h"

typedef struct nir_shader nir_shader;
typedef struct nir_shader_compiler_options nir_shader_compiler_options;

/* What the core does itself; the rest is for NIR's own passes to take apart. A shader is made with these. */
extern const nir_shader_compiler_options pvr_nir_options;

/* what a group finds in its part of PVR_SHARED_GROUP_MEMORY */
#define PVR_GROUP_ID            0u      /* which group it is, three words: a small program puts them there first */
#define PVR_GROUP_OWN           16u     /* Metal's threadgroup memory */

/* a texture buffer is an image of rows this long; PVR_SHARED_TEXTURE_SIZE says how many texels it has, 1, 1 and 1 */
#define PVR_TEXTURE_BUFFER_ROW  8192u

struct pvr_program {
	uint32_t *words;                /* free() */
	unsigned count;
	unsigned temps;                 /* registers an instance needs */
	struct pvr_shared *shared;      /* what goes into the shared registers. free() */
	unsigned n_shared, shared_words;
	void *tables;                   /* what is behind PVR_SHARED_TABLES, or NULL. free() */
	unsigned table_bytes;
	unsigned group_bytes;           /* a group's part of the group memory, or 0. The driver can add to it: what a dispatch brings is behind */
	unsigned scratch_bytes;         /* memory an instance needs for itself, or 0 */
	bool local_ids;                 /* input 0 is the instance's x in its group, input 1 its y and, from bit 16 on, its z */
	struct pvr_vertex_program vertex;       /* these two: of such a shader */
	struct pvr_fragment_program fragment;
	const char *wrong;              /* why there is no program */
};

/* `nir` is changed on the way and stays the caller's. False: program.wrong. The first is for compute shaders */
bool pvr_nir_compile(nir_shader *nir, struct pvr_program *program);
bool pvr_nir_compile_vertex(nir_shader *nir, const struct pvr_vertex_state *state, struct pvr_program *program);
bool pvr_nir_compile_fragment(nir_shader *nir, const struct pvr_fragment_state *state, struct pvr_program *program);
void pvr_program_end(struct pvr_program *program);

#endif /* PVR_NIR_H */
