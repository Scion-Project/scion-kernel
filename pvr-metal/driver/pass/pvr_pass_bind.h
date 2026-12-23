/* SPDX-License-Identifier: MIT-0 */
/* What a draw or a dispatch gives one shader, made into what the lists are written from (stream/pvr_bindings.h). */
#ifndef PVR_PASS_BIND_H
#define PVR_PASS_BIND_H

#include "pvr_pass_object.h"
#include "pvr_pipeline_object.h"

/* as struct mm_draw and struct mm_dispatch have it */
struct pvr_given {
	const struct mm_buffer_binding *buffers;
	uint32_t buffer_mask;                   /* the others are not even zeros */
	struct mm_image *const *textures;
	struct mm_sampler *const *samplers;
	uint32_t n_textures, n_samplers;
	uint32_t written;                       /* textures a shader may write */
};

/* Where all this goes. `stage`: 0 for vertices and groups, 1 for fragments; kinds: MM_USE_ of a constant and a device buffer */
struct pvr_bound {
	struct pvr_bindings *bindings;
	struct mm_uses *uses;
	unsigned stage;
	uint8_t constant, device;
};

/* One buffer. *changed is set if it is another than before. False, with the error set: no memory */
bool pvr_pass_buffer(struct mm_pass *pass, const struct pvr_bound *to, unsigned index, const struct mm_buffer_binding *from, bool *changed);
/* All that the shader wants but vertex buffers. all: it is another shader than the last one, whatever is bound counts as used */
bool pvr_pass_bind(struct mm_pass *pass, const struct pvr_bound *to, const struct pvr_wants *wants, const struct pvr_given *given, bool all,
    bool *changed);

#endif /* PVR_PASS_BIND_H */
