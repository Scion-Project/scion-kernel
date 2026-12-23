/* SPDX-License-Identifier: MIT-0 */
/* Draws: what is another than for the last one is put into the encoder of stream/pvr_draw.h, which writes only that. */
#include "pvr_pass_bind.h"

#include "mm_log.h"

#include <string.h>

/* `now` is what the encoder has from here on; true: that is something else than before. Structures without gaps only */
static bool
pvr_draw_other(void *has, const void *now, size_t bytes)
{
	if (memcmp(has, now, bytes) == 0) {
		return false;
	}
	memcpy(has, now, bytes);
	return true;
}

/* -- the pipeline -- */

/* The words of a pixel are laid out by the pass, and the fragment shader is compiled for that */
static bool
pvr_draw_pipeline(struct mm_pass *pass, const struct mm_pipeline *p)
{
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		const struct pvr_pass_target *t = &pass->target[i];

		if (p->formats[i] != 0 && (p->formats[i] != t->format || p->at[i] != t->at)) {
			mm_set_error(MM_DRIVER ": not supported: a pipeline for format %u as colour attachment %u, in a pass that has %u%s", p->formats[i], i,
			    t->format, p->formats[i] == t->format ? ", and others before it than the pipeline knows" : "");
			return false;
		}
	}
	if (p->samples_log2 != pass->samples_log2) {
		mm_set_error(MM_DRIVER ": not supported: a pipeline for %u samples a pixel, in a pass that has %u", 1u << p->samples_log2,
		    1u << pass->samples_log2);
		return false;
	}
	pass->pipeline = p;
	pass->encoder.pipeline = &p->pipeline;
	return true;
}

/* -- what is not bound to anything -- */

static uint32_t
pvr_draw_place(struct mm_pass *pass, const struct mm_draw *d)
{
	const double *v = d->viewport;
	const uint32_t *s = d->scissor;
	const struct pvr_viewport viewport = v[2] == 0 ? (struct pvr_viewport){ 0, 0, (float)pass->width, (float)pass->height, 0, 1 } :
	    (struct pvr_viewport){ (float)v[0], (float)v[1], (float)v[2], (float)v[3], (float)v[4], (float)v[5] };
	struct pvr_rectangle scissor = { .x1 = (uint16_t)pass->width, .y1 = (uint16_t)pass->height };
	bool other;

	if (s[2] != 0) {
		scissor = (struct pvr_rectangle){ .x0 = (uint16_t)MIN2(s[0], pass->width), .y0 = (uint16_t)MIN2(s[1], pass->height),
			.x1 = (uint16_t)MIN2((uint64_t)s[0] + s[2], pass->width), .y1 = (uint16_t)MIN2((uint64_t)s[1] + s[3], pass->height) };
	}
	other = pvr_draw_other(&pass->encoder.viewport, &viewport, sizeof(viewport));
	other |= pvr_draw_other(&pass->encoder.scissor, &scissor, sizeof(scissor));
	return other ? PVR_CHANGED_PLACE : 0;
}

/* a compare function and operations have the same numbers here as in Metal */
static struct pvr_stencil
pvr_draw_stencil(const struct mm_stencil_side *side, uint8_t reference)
{
	return (struct pvr_stencil){ .compare = (enum pvr_compare)side->compare, .fail = (enum pvr_stencil_op)side->fails,
		.depth_fail = (enum pvr_stencil_op)side->depth_fails, .pass = (enum pvr_stencil_op)side->passes, .read = side->read_mask,
		.write = side->write_mask, .reference = reference };
}

static bool
pvr_draw_same_stencil(const struct pvr_stencil *a, const struct pvr_stencil *b)
{
	return a->compare == b->compare && a->fail == b->fail && a->depth_fail == b->depth_fail && a->pass == b->pass && a->read == b->read &&
	    a->write == b->write && a->reference == b->reference;
}

static uint32_t
pvr_draw_depth(struct mm_pass *pass, const struct mm_draw_zs *zs)
{
	struct pvr_encoder *e = &pass->encoder;
	const bool depth = zs->set && pass->has_depth, stencil = zs->set && pass->has_stencil && zs->state.stencil;
	const enum pvr_compare compare = depth ? (enum pvr_compare)zs->state.compare : PVR_ALWAYS;
	const bool keeps = depth && zs->state.writes;
	const struct pvr_stencil none = { 0 }, front = stencil ? pvr_draw_stencil(&zs->state.front, zs->reference_front) : none,
		back = stencil ? pvr_draw_stencil(&zs->state.back, zs->reference_back) : none;
	const float bias[3] = { pass->has_depth ? zs->bias : 0, pass->has_depth ? zs->slope_scale : 0, pass->has_depth ? zs->bias_clamp : 0 };
	const bool biased = bias[0] != 0 || bias[1] != 0;
	uint32_t changed = 0;

	if (e->depth != compare || e->keeps_depth != keeps || e->stencil != stencil || !pvr_draw_same_stencil(&e->front, &front) ||
	    !pvr_draw_same_stencil(&e->back, &back)) {
		e->depth = compare;
		e->keeps_depth = keeps;
		e->stencil = stencil;
		e->front = front;
		e->back = back;
		changed |= PVR_CHANGED_STATE;
	}
	if (e->bias != biased || (biased && (e->bias_constant != bias[0] || e->bias_slope != bias[1] || e->bias_clamp != bias[2]))) {
		e->bias = biased;
		e->bias_constant = bias[0];
		e->bias_slope = bias[1];
		e->bias_clamp = bias[2];
		changed |= PVR_CHANGED_BIAS;
	}
	return changed;
}

static uint32_t
pvr_draw_state(struct mm_pass *pass, const struct mm_draw *d)
{
	struct pvr_encoder *e = &pass->encoder;
	const enum pvr_cull cull = d->cull_front ? PVR_CULL_FRONT : d->cull_back ? PVR_CULL_BACK : PVR_CULL_NONE;
	uint32_t changed = pvr_draw_place(pass, d) | pvr_draw_depth(pass, &d->zs);

	if (e->cull != cull || e->front_is_ccw != d->front_ccw) {
		e->cull = cull;
		e->front_is_ccw = d->front_ccw;
		changed |= PVR_CHANGED_STATE;
	}
	if (pass->pipeline->fragment_wants.blend_color && pvr_draw_other(e->fragment.blend_color, d->blend_color, sizeof(d->blend_color))) {
		changed |= PVR_CHANGED_FRAGMENT;
	}
	return changed;
}

/* -- what is bound -- */

/* The part of a vertex buffer that a draw without indices reads. Which vertices indices name is not looked for: that
 * would be a read of every one of them, for a range that is only used to know what overlaps */
static void
pvr_draw_vertices_used(struct mm_pass *pass, const struct mm_draw *d, unsigned slot)
{
	const struct mm_pipeline *p = pass->pipeline;
	const uint64_t gpu = d->vertex_buffers[slot], size = d->vertex_buffer_size[slot];
	uint64_t from = 0, to = size;

	if (d->index_size == 0) {
		from = MIN2((uint64_t)p->slot_stride[slot] * d->vertex_start, size);
		to = MIN2((uint64_t)p->slot_stride[slot] * ((uint64_t)d->vertex_start + d->vertex_count - 1) + p->slot_bytes[slot], size);
	}
	if (gpu != 0) {
		mm_uses_add(&pass->early, gpu + from, to - from, false, MM_USE_VERTEX, slot);
	}
}

static bool
pvr_draw_vertex_buffers(struct mm_pass *pass, const struct pvr_bound *to, const struct mm_draw *d, bool *changed)
{
	for (unsigned slot = 0; slot < pass->pipeline->slots; slot++) {
		const struct mm_buffer_binding from = { .gpu = d->vertex_buffers[slot], .cpu = d->vertex_bytes[slot],
			.size = (uint32_t)MIN2(d->vertex_buffer_size[slot], UINT32_MAX) };

		if (!pvr_pass_buffer(pass, to, pass->pipeline->slot_at[slot], &from, changed)) {
			return false;
		}
		pvr_draw_vertices_used(pass, d, slot);
	}
	return true;
}

static uint32_t
pvr_draw_mask(const struct mm_draw *d, unsigned stage)
{
	uint32_t mask = 0;

	if (d->buffer_mask_valid) {
		return d->buffer_mask[stage];
	}
	for (unsigned i = 0; i < MM_MAX_BUFFERS; i++) {
		mask |= d->buffers[stage][i].size != 0 ? 1u << i : 0;
	}
	return mask;
}

static bool
pvr_draw_bind(struct mm_pass *pass, const struct mm_draw *d, bool all, uint32_t *changed)
{
	const struct pvr_bound vertex = { &pass->encoder.vertex, &pass->early, 0, MM_USE_VS_CONSTANT, MM_USE_VS_DEVICE };
	const struct pvr_bound fragment = { &pass->encoder.fragment, &pass->uses, 1, MM_USE_FS_CONSTANT, MM_USE_FS_DEVICE };
	const struct pvr_given to_vertex = { d->buffers[0], pvr_draw_mask(d, 0), d->vs_textures, d->vs_samplers, d->vs_texture_count,
		d->vs_sampler_count, ~0u };
	const struct pvr_given to_fragment = { d->buffers[1], pvr_draw_mask(d, 1), d->textures, d->samplers, d->texture_count, d->sampler_count, ~0u };
	bool other[2] = { false, false };

	if (!pvr_draw_vertex_buffers(pass, &vertex, d, &other[0]) ||
	    !pvr_pass_bind(pass, &vertex, &pass->pipeline->vertex_wants, &to_vertex, all, &other[0]) ||
	    !pvr_pass_bind(pass, &fragment, &pass->pipeline->fragment_wants, &to_fragment, all, &other[1])) {
		return false;
	}
	*changed |= (other[0] ? PVR_CHANGED_VERTEX : 0) | (other[1] ? PVR_CHANGED_FRAGMENT : 0);
	return true;
}

/* -- the draw -- */

static struct pvr_draw
pvr_draw_numbers(const struct mm_draw *d)
{
	return (struct pvr_draw){ .primitive = (enum pvr_primitive)d->primitive, .indexed = d->index_size != 0, .base = d->base_vertex,
		.numbers = { d->vertex_count, MAX2(d->instance_count, 1), d->index_size != 0 ? 0 : d->vertex_start, d->base_instance },
		.indices = { .va = d->index_gpu, .bytes = d->vertex_count * d->index_size, .wide = d->index_size == 4 } };
}

bool
mm_pass_draw(struct mm_pass *pass, const struct mm_draw *d)
{
	const bool all = pass->pipeline != d->pipeline;
	const struct pvr_draw draw = pvr_draw_numbers(d);
	uint32_t changed = 0;
	struct pvr_say say = { 0 };
	enum pvr_result result;

	if (pass->ended || pass->compute) {
		mm_set_error(MM_DRIVER ": a draw in a %s", pass->compute ? "compute pass" : "pass that has ended");
		return false;
	}
	if (d->vertex_count == 0) {
		return true;
	}
	if (d->index_size != 0 && ((d->index_size != 2 && d->index_size != 4) || d->index_gpu == 0 || d->vertex_count > UINT32_MAX / d->index_size)) {
		mm_set_error(MM_DRIVER ": not supported: %u indices of %u bytes at 0x%llx", d->vertex_count, d->index_size, (unsigned long long)d->index_gpu);
		return false;
	}
	if ((all && !pvr_draw_pipeline(pass, d->pipeline)) || !pvr_draw_bind(pass, d, all, &changed)) {
		/* half of it may be in the encoder: the next draw says everything again */
		pass->pipeline = NULL;
		pass->encoder.changed = PVR_CHANGED_ALL;
		return false;
	}
	pass->encoder.changed |= changed | pvr_draw_state(pass, d);
	if (d->index_size != 0) {
		mm_uses_add(&pass->early, d->index_gpu, draw.indices.bytes, false, MM_USE_INDEX, 0);
	}
	do {
		result = pvr_list_draw(&pass->picture.list, &pass->encoder, &draw, &say);
	} while (pvr_pass_again(pass, &result, &say, "a draw"));
	pass->drawn.draws += result == PVR_OK;
	return result == PVR_OK;
}
