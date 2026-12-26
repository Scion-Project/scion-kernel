/* SPDX-License-Identifier: MIT-0 */
/*
 * A compiled shader and what a driver has to know of it. Nothing of Mesa is needed to read this, so that what starts
 * shaders (pvr-metal/stream) can be built and tested without it. Slots are numbers of Mesa's enum gl_varying_slot, and
 * mean nothing there but "the same one".
 */
#ifndef PVR_PROGRAM_H
#define PVR_PROGRAM_H

#include <stdbool.h>
#include <stdint.h>

/* -- registers all instances share -- */

#define PVR_SHAREDS_MOST        480u    /* an operand can name 512; the rest is the driver's */

/* what the driver puts into the shared registers before a shader starts */
enum pvr_shared_kind {
	PVR_SHARED_NUMBER,              /* `index` itself */
	PVR_SHARED_BUFFER,              /* the address of a buffer the shader may write, two registers */
	PVR_SHARED_CONSTANTS,           /* ... of one it only reads */
	PVR_SHARED_TABLES,              /* ... of the shader's own: the program brings what is in it, two registers */
	PVR_SHARED_BUFFER_BYTES,        /* the size of a buffer */
	PVR_SHARED_GROUPS,              /* how many groups there are, three registers */
	PVR_SHARED_GRID,                /* how many instances there are, all groups together, three registers */
	PVR_SHARED_FIRST_GROUP,         /* what the number of a group in this list is counted from, three registers */
	PVR_SHARED_FIRST_INSTANCE,      /* ... and that of its first instance, three registers */
	PVR_SHARED_GROUP_SIZE,          /* how many instances a group has in each direction, three registers */
	PVR_SHARED_GROUP_MEMORY,        /* the address of the groups' own memory, two registers: PVR_GROUP_ID, PVR_GROUP_OWN */
	PVR_SHARED_GROUP_BYTES,         /* ... how much of it a group has */
	PVR_SHARED_SCRATCH,             /* the address of the instances' own memory (pvr_scratch.h), two registers */
	PVR_SHARED_SCRATCH_STRIDE,      /* ... how far one cluster's is from the next one's */
	PVR_SHARED_TEXTURE,             /* the handle of an image's state (state/pvr_image.h) */
	PVR_SHARED_TEXTURE_SIZE,        /* width, height, depth or how many layers, how many levels: four registers */
	PVR_SHARED_TEXTURE_PACK,        /* how a texel is stored: pack of state/pvr_pixel.h, then whether it is sRGB, two registers */
	PVR_SHARED_SAMPLER,             /* the handle of a sampler's state (state/pvr_sampler.h) */
	PVR_SHARED_SAMPLER_FETCH,       /* ... of pvr_sampler_fetch */
	PVR_SHARED_BLEND_COLOR,         /* the constant colour of a pipeline's blending, four registers */
	PVR_SHARED_BLEND_HALVES,        /* ... as halves, two registers */
};

struct pvr_shared {
	enum pvr_shared_kind kind;
	uint32_t index;                 /* which buffer, texture or sampler, or the number */
	uint32_t at;                    /* the first of its registers */
	uint32_t words;
};

/* -- vertices -- */

/* the words of a vertex's position; what it gives to fragments comes behind them */
#define PVR_POSITION_WORDS      4u
#define PVR_LINKS_MOST          64u     /* outputs or inputs, each of up to four words */

/*
 * What a vertex shader gives, words one after the other: the position, what is for fragments, and then, if there are any,
 * the point's size, the viewport, the layer and the clip distances.
 */
struct pvr_output {
	uint8_t slot;                   /* enum gl_varying_slot */
	uint8_t parts;                  /* words */
	uint8_t at;                     /* the first of them */
};

struct pvr_vertex_program {
	struct pvr_output output[PVR_LINKS_MOST];
	unsigned n_outputs;
	unsigned words;                 /* all of them together */
	/* what the fragment shader it was made for (struct pvr_vertex_state) gets of them, in this order behind the position:
	 * words over w, the first corner's, not over w. 0 without one */
	uint8_t smooth, flat, linear;
	bool gives_size, gives_viewport, gives_layer;
	uint8_t clips;                  /* a bit for each clip distance */
	/* input 0 is the vertex's number and input 1 the instance's, both with the draw's first one. Set: input 2 is the
	 * draw's first vertex, input 3 its first instance */
	bool bases;
};

/* -- fragments -- */

/* what a coefficient of a fragment is made of */
enum pvr_input_kind {
	PVR_INPUT_OVER_W,               /* 1 / w */
	PVR_INPUT_SMOOTH,               /* a vertex's output, over w */
	PVR_INPUT_LINEAR,               /* ... not over w */
	PVR_INPUT_FLAT,                 /* ... the provoking vertex's */
	PVR_INPUT_POINT,                /* where in its point it is, two parts */
	PVR_INPUT_PRIMITIVE,            /* the triangle's number */
	PVR_INPUT_DEPTH,
};

struct pvr_input {
	enum pvr_input_kind kind;
	uint8_t slot;                   /* enum gl_varying_slot */
	uint8_t parts;                  /* coefficients: the first words of that output */
	uint8_t at;                     /* the first of them */
};

struct pvr_fragment_program {
	struct pvr_input input[PVR_LINKS_MOST];
	unsigned n_inputs;
	unsigned coefficients;          /* all of them together */
	/* it says itself whether it is there; then also: how deep it is, and which samples it covers */
	bool gives_result, gives_depth, gives_samples;
	bool kills;                     /* it may not be there */
	bool stores;                    /* to memory. `early`: only what is seen does */
	bool early;
	bool reads_pixel;               /* what earlier fragments left there: where a pixel has several samples, once for each */
	bool each_sample;               /* it asks which sample it is or for something at that place, or the core blends: once for each as well */
	bool through;                   /* something of what is behind it stays: blended, or a target it does not write all of */
	uint8_t targets;                /* a bit for each one it writes */
};

/* -- all kinds -- */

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
	bool meets;                     /* a group is in several tasks, which wait for each other: what starts it has to say so */
	bool atomics;                   /* it changes memory with atomics, a group's own too: the kernel is told which jobs do */
	struct pvr_vertex_program vertex;       /* these two: of such a shader */
	struct pvr_fragment_program fragment;
	const char *wrong;              /* why there is no program */
};

void pvr_program_end(struct pvr_program *program);

#endif /* PVR_PROGRAM_H */
