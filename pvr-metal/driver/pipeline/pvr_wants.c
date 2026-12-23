/* SPDX-License-Identifier: MIT-0 */
#include "pvr_pipeline_object.h"

/* `index` as a bit, of what Metal has a number for */
static uint32_t
pvr_want(uint32_t index)
{
	return index < 32 ? 1u << index : 0;
}

void
pvr_wants_take(struct pvr_wants *wants, const struct pvr_compiled *compiled)
{
	const struct pvr_program *program = &compiled->program;

	*wants = (struct pvr_wants){ .written_buffers = compiled->facts.written_buffers, .written_textures = compiled->facts.written_images,
		.constant_bytes = compiled->facts.constant_bytes, .scratch = program->scratch_bytes != 0 };
	for (unsigned i = 0; i < program->n_shared; i++) {
		const struct pvr_shared *s = &program->shared[i];

		switch (s->kind) {
		case PVR_SHARED_BUFFER:
		case PVR_SHARED_CONSTANTS:
		case PVR_SHARED_BUFFER_BYTES:
			wants->buffers |= pvr_want(s->index);
			break;
		case PVR_SHARED_TEXTURE:
		case PVR_SHARED_TEXTURE_SIZE:
		case PVR_SHARED_TEXTURE_PACK:
			wants->textures |= pvr_want(s->index);
			break;
		case PVR_SHARED_SAMPLER:
			wants->samplers |= pvr_want(s->index);
			break;
		case PVR_SHARED_BLEND_COLOR:
		case PVR_SHARED_BLEND_HALVES:
			wants->blend_color = true;
			break;
		default:
			break;
		}
	}
}
