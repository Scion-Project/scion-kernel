/* SPDX-License-Identifier: MIT-0 */
#include "pvr_render_state.h"

#include "mm_log.h"
#include "mm_pass.h"
#include "hakios.pvr_pass.h"
#include "pvr_formats.h"

#include "util/format/u_format.h"

#include "mesa/air_function.h"

/* -- targets -- */

/* MTLBlendFactor. Those of a second colour are refused where a blend state is packed (state/pvr_states.c) */
static enum pipe_blendfactor
pvr_blend_factor(uint8_t factor)
{
	static const uint8_t factors[] = {
		PIPE_BLENDFACTOR_ZERO, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_SRC_COLOR, PIPE_BLENDFACTOR_INV_SRC_COLOR,
		PIPE_BLENDFACTOR_SRC_ALPHA, PIPE_BLENDFACTOR_INV_SRC_ALPHA, PIPE_BLENDFACTOR_DST_COLOR, PIPE_BLENDFACTOR_INV_DST_COLOR,
		PIPE_BLENDFACTOR_DST_ALPHA, PIPE_BLENDFACTOR_INV_DST_ALPHA, PIPE_BLENDFACTOR_SRC_ALPHA_SATURATE,
		PIPE_BLENDFACTOR_CONST_COLOR, PIPE_BLENDFACTOR_INV_CONST_COLOR, PIPE_BLENDFACTOR_CONST_ALPHA, PIPE_BLENDFACTOR_INV_CONST_ALPHA,
	};

	return (enum pipe_blendfactor)factors[factor < ARRAY_SIZE(factors) ? factor : 0];
}

/* MTLBlendOperation: add, subtract, reverse subtract, min, max */
static enum pipe_blend_func
pvr_blend_operation(uint8_t operation)
{
	static const uint8_t operations[] = { PIPE_BLEND_ADD, PIPE_BLEND_SUBTRACT, PIPE_BLEND_REVERSE_SUBTRACT, PIPE_BLEND_MIN, PIPE_BLEND_MAX };

	return (enum pipe_blend_func)operations[operation < ARRAY_SIZE(operations) ? operation : 0];
}

static nir_lower_blend_channel
pvr_blend_channel(const struct mm_blend_state *blend, unsigned part)
{
	if (!blend->set || !blend->blends) {
		return (nir_lower_blend_channel){ PIPE_BLEND_ADD, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_ZERO };
	}
	return (nir_lower_blend_channel){ pvr_blend_operation(blend->operation[part]), pvr_blend_factor(blend->source[part]),
		pvr_blend_factor(blend->destination[part]) };
}

/* the targets' words are one behind the other in a pixel, as pvr_picture_words() puts them for the pass */
bool
pvr_render_targets(const struct mm_pipeline_desc *desc, struct mm_pipeline *pipeline, struct pvr_fragment_state *state)
{
	unsigned at = 0;

	memset(state, 0, sizeof(*state));
	state->samples_log2 = pipeline->samples_log2;
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		const enum pipe_format format = desc->color_formats[i] != 0 ? mm_pipe_format(desc->color_formats[i]) : PIPE_FORMAT_NONE;
		struct pvr_target *t = &state->target[i];
		const unsigned words = format != PIPE_FORMAT_NONE ? pvr_storage_words(format) : 0;

		if (desc->color_formats[i] == 0) {
			continue;
		}
		if (words == 0 || at + words > PVR_PASS_PIXEL_WORDS) {
			mm_set_error(MM_DRIVER ": not supported: colour attachment %u of format %llu%s", i, (unsigned long long)desc->color_formats[i],
			    words != 0 ? ": all of them together are more than a pixel can have" : "");
			return false;
		}
		t->blend.format = format;
		t->blend.rgb = pvr_blend_channel(&desc->blend[i], 0);
		t->blend.alpha = pvr_blend_channel(&desc->blend[i], 1);
		t->blend.colormask = desc->blend[i].set ? desc->blend[i].color_mask : 0xf;
		t->at = pipeline->at[i] = (uint8_t)at;
		at += words;
	}
	return true;
}

/* -- attributes -- */

/* a bit for each buffer the function has an argument for. NULL: one of the driver's own, which have none */
static uint32_t
pvr_function_buffers(const struct mm_air_function *function)
{
	uint32_t buffers = 0;

	for (unsigned i = 0; function != NULL && i < function->info.num_resources; i++) {
		const struct air_resource *r = &function->info.resources[i];

		if ((r->kind == AIR_RESOURCE_CONSTANT_BUFFER || r->kind == AIR_RESOURCE_DEVICE_BUFFER) && r->index < 32) {
			buffers |= 1u << r->index;
		}
	}
	return buffers;
}

/* The shader reads its attributes from buffers like any other. The shared layer has them in slots of their own, so each one
 * gets the number of a buffer the function does not have */
static bool
pvr_render_slots(const struct mm_pipeline_desc *desc, struct mm_pipeline *pipeline)
{
	uint32_t left = ~pvr_function_buffers(desc->vs_air) & ((1u << MM_MAX_BUFFERS) - 1);

	for (unsigned i = 0; i < desc->attribute_count; i++) {
		if (desc->attributes[i].format != 0) {
			pipeline->slots = MAX2(pipeline->slots, (uint8_t)(desc->attributes[i].buffer + 1));
		}
	}
	for (unsigned slot = 0; slot < pipeline->slots; slot++) {
		if (left == 0 || slot == PVR_SLOTS_MOST) {
			mm_set_error(MM_DRIVER ": not supported: a vertex function with more buffers than there are");
			return false;
		}
		pipeline->slot_at[slot] = (uint8_t)util_logbase2(left);
		left &= ~(1u << pipeline->slot_at[slot]);
	}
	return true;
}

bool
pvr_render_attributes(const struct mm_pipeline_desc *desc, struct mm_pipeline *pipeline, struct pvr_vertex_state *state)
{
	memset(state, 0, sizeof(*state));
	if (!pvr_render_slots(desc, pipeline)) {
		return false;
	}
	for (unsigned i = 0; i < desc->attribute_count; i++) {
		const struct mm_vertex_attribute *a = &desc->attributes[i];

		if (a->format == 0) {
			continue;
		}
		state->attribute[i] = (struct pvr_attribute){ .format = pvr_vertex_format(a->format), .buffer = pipeline->slot_at[a->buffer],
			.offset = a->offset, .stride = desc->buffer_stride[a->buffer], .step = PVR_STEP_VERTEX };
		if (state->attribute[i].format == PIPE_FORMAT_NONE) {
			mm_set_error(MM_DRIVER ": not supported: vertex format %u of attribute %u", a->format, i);
			return false;
		}
		pipeline->slot_stride[a->buffer] = desc->buffer_stride[a->buffer];
		pipeline->slot_bytes[a->buffer] = MAX2(pipeline->slot_bytes[a->buffer],
		    a->offset + util_format_get_blocksize(state->attribute[i].format));
	}
	return true;
}
