/* SPDX-License-Identifier: MIT-0 */
/* What a driver tells the compiler about a pipeline's vertices and targets. What the programs say back: pvr_program.h. */
#ifndef PVR_GRAPHICS_H
#define PVR_GRAPHICS_H

#include "../pvr_program.h"
#include "nir_lower_blend.h"

#include <stdbool.h>
#include <stdint.h>

/* -- vertices -- */

#define PVR_ATTRIBUTES_MOST     16u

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
	/* what comes behind it: outputs are the words this one reads, in the order the core wants them, and no others.
	 * NULL: all there are, in the order of their slots, which nothing can be drawn with */
	const struct pvr_fragment_program *fragment;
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
	uint8_t samples_log2;           /* 0: a pixel has one, and it is in its middle */
};

/* how many words of a pixel's storage a target needs; 0: nothing can be drawn to that */
unsigned pvr_storage_words(enum pipe_format format);

#endif /* PVR_GRAPHICS_H */
