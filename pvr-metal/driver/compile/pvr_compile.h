/* SPDX-License-Identifier: MIT-0 */
/* Metal's functions made into programs of the core, or taken from the disk where they were made before. */
#ifndef PVR_COMPILE_H
#define PVR_COMPILE_H

#include "mm_argbuf.h"
#include "mm_shader.h"

#include "compiler/shader_enums.h"

#include "pvr_builtin.h"
#include "pvr_device.h"
#include "pvr_graphics.h"

/* what the function itself says, beside what the compiler found it to need (struct pvr_program). As it is on the disk */
struct pvr_facts {
	uint32_t constant_buffers, device_buffers;      /* bit n: Metal's buffer n is one */
	uint32_t images;                                /* bit n: texture n is written, or read as an image */
	uint32_t written_buffers, written_images;       /* ... and there is something in the shader that stores into it */
	uint32_t constant_bytes[32];                    /* how much of a constant buffer it can read; 0: nobody says */
	uint32_t threadgroup_bytes;                     /* arrays of its own in threadgroup memory */
	uint32_t threadgroup_arg, threadgroup_arg_base; /* it takes some of the dispatch's, and from there on */
	struct mm_argbuf argbuf;                        /* what it finds in argument buffers */
};

struct pvr_compiled {
	struct pvr_program program;
	struct pvr_facts facts;
};

/* a function with the visible ones it calls (MTLLinkedFunctions), or one of the driver's own */
struct pvr_source {
	const struct mm_air_function *function;         /* NULL: `builtin` */
	const struct mm_air_function *const *linked;
	unsigned n_linked;
	struct pvr_builtin builtin;
};

const char *pvr_source_name(const struct pvr_source *source);
mesa_shader_stage pvr_source_stage(const struct pvr_source *source);

/*
 * False, with the error set: not translated, not compiled, or not in the cache for a caller that only wants what is. True:
 * end it with pvr_program_end(). The structures of state are part of the key: zeros first, then what is set
 */
bool pvr_compile_kernel(struct mm_device *dev, const struct mm_air_function *function, struct pvr_compiled *out);
/* vertex: its outputs have the names this one's inputs are found by; NULL for one of the driver's own */
bool pvr_compile_fragment(struct mm_device *dev, const struct pvr_source *source, const struct mm_air_function *vertex,
    const struct pvr_fragment_state *state, struct pvr_compiled *out);
/* behind the fragment shader: ->fragment has what is read of it */
bool pvr_compile_vertex(struct mm_device *dev, const struct pvr_source *source, const struct pvr_vertex_state *state, struct pvr_compiled *out);

/* its words and tables are where the core runs them, and not needed here any more */
void pvr_program_placed(struct pvr_program *program);

/* how long a table of textures or samplers has to be for a program: the highest one it uses, and one more */
unsigned pvr_program_textures(const struct pvr_program *program);
unsigned pvr_program_samplers(const struct pvr_program *program);

#endif /* PVR_COMPILE_H */
