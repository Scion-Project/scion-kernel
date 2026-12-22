/* SPDX-License-Identifier: MIT-0 */
/* What a driver tells the compiler about a pipeline's vertices and targets, and what the programs say back. */
#ifndef PVR_GRAPHICS_H
#define PVR_GRAPHICS_H

#include "nir_lower_blend.h"

#include <stdbool.h>
#include <stdint.h>

/* -- vertices -- */

#define PVR_ATTRIBUTES_MOST     16u
/* the words of a vertex's position; what it gives to fragments comes behind them */
#define PVR_POSITION_WORDS      4u
#define PVR_LINKS_MOST          32u

/* what an attribute goes on with */
enum pvr_step { PVR_STEP_VERTEX, PVR_STEP_INSTANCE, PVR_STEP_NONE };

/* the shader reads them itself, out of the buffers it is given (PVR_SHARED_CONSTANTS) */
struct pvr_attribute {
	enum pipe_format format;        /* PIPE_FORMAT_NONE: there is none */
	uint32_t buffer;
	uint32_t offset, stride;        /* bytes */
	enum pvr_step step;
	uint32_t rate;                  /* PVR_STEP_INSTANCE: how many instances share one */
};

struct pvr_vertex_state {
	struct pvr_attribute attribute[PVR_ATTRIBUTES_MOST];    /* by Metal's [[attribute(n)]] */
};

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
	/* input 0 is the vertex's number and input 1 the instance's, both with the draw's first one. Set: input 2 is the
	 * draw's first vertex, input 3 its first instance */
	bool bases;
};

/* -- fragments -- */

#define PVR_TARGETS_MOST        8u

/* a target of a render pass: its format, how it is blended (ONE, ZERO, ADD: not at all) and what is written */
struct pvr_target {
	nir_lower_blend_rt blend;       /* PIPE_FORMAT_NONE: there is none */
	uint8_t at;                     /* the first of its words in the pixel's storage: pvr_storage_words() of them */
};

struct pvr_fragment_state {
	struct pvr_target target[PVR_TARGETS_MOST];
};

/* what a coefficient of a fragment is made of */
enum pvr_input_kind {
	PVR_INPUT_OVER_W,               /* 1 / w */
	PVR_INPUT_SMOOTH,               /* a vertex's output, over w */
	PVR_INPUT_LINEAR,               /* ... not over w. VARYING_SLOT_PNTC: where in its point it is */
	PVR_INPUT_FLAT,                 /* ... the provoking vertex's */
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
	bool reads_pixel;               /* what earlier fragments left there */
	uint8_t targets;                /* a bit for each one it writes */
};

/* how many words of a pixel's storage a target needs; 0: nothing can be drawn to that */
unsigned pvr_storage_words(enum pipe_format format);

#endif /* PVR_GRAPHICS_H */
