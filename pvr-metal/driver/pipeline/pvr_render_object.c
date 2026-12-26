/* SPDX-License-Identifier: MIT-0 */
#include "pvr_render_state.h"

#include "mm_log.h"

#include <stdlib.h>

/* what no shader says of itself */
static const char *
pvr_render_refusal(const struct mm_pipeline_desc *desc, uint8_t *samples_log2)
{
	if ((desc->vs_air == NULL) != (desc->fs_air == NULL)) {
		return "one function of its own and one of the driver's"; /* their varyings have no names to be found by */
	}
	if (!pvr_device_samples(desc->sample_count, samples_log2)) {
		return "that many samples a pixel (MM_MSAA=1: 4)";
	}
	return desc->alpha_to_coverage ? "alpha to coverage" : NULL;
}

/* the fragment shader comes first: the vertex shader gives what that one reads, and no more */
static bool
pvr_render_compile(struct mm_pipeline *p, const struct mm_pipeline_desc *desc)
{
	const struct pvr_source vertex = { desc->vs_air, desc->vs_linked, desc->vs_linked_count, { .kind = desc->vs } };
	const struct pvr_source fragment = { desc->fs_air, desc->fs_linked, desc->fs_linked_count,
		{ .kind = desc->fs, .conv = desc->conv, .solid = desc->solid_color } };
	struct pvr_fragment_state targets;
	struct pvr_vertex_state attributes;

	if (!pvr_render_targets(desc, p, &targets) || !pvr_render_attributes(desc, p, &attributes) ||
	    !pvr_compile_fragment(p->device, &fragment, desc->vs_air, &targets, &p->fragment)) {
		return false;
	}
	attributes.fragment = &p->fragment.program.fragment;
	return pvr_compile_vertex(p->device, &vertex, &attributes, &p->vertex);
}

static const char *
pvr_function_name(const struct mm_air_function *function, enum mm_builtin_shader builtin)
{
	return function != NULL ? mm_air_function_name(function) : pvr_builtin_name(builtin);
}

static bool
pvr_render_shelve(struct mm_pipeline *p, const struct mm_pipeline_desc *desc)
{
	const struct pvr_pipeline_state state = { .vertex = &p->vertex_shader, .fragment = &p->fragment_shader,
		.samples_log2 = p->samples_log2 };
	struct mm_device *dev = p->device;
	struct pvr_say say = { 0 };
	enum pvr_result result;

	if (!pvr_shader_shelve(dev, &p->fragment_shader, &p->fragment.program, &p->use, pvr_function_name(desc->fs_air, desc->fs)) ||
	    !pvr_shader_shelve(dev, &p->vertex_shader, &p->vertex.program, &p->use, pvr_function_name(desc->vs_air, desc->vs))) {
		return false;
	}
	do {
		result = pvr_pipeline_make(&p->pipeline, &state, &dev->shelf.rooms, &say);
	} while (pvr_shelf_again(&dev->shelf, &p->use, &result, &say, 0));
	if (result != PVR_OK) {
		mm_set_error(MM_DRIVER ": not supported: functions %s and %s: %s", pvr_function_name(desc->vs_air, desc->vs),
		    pvr_function_name(desc->fs_air, desc->fs), say.why);
	}
	return result == PVR_OK;
}

struct mm_pipeline *
mm_pipeline_new(struct mm_device *dev, const struct mm_pipeline_desc *desc)
{
	uint8_t samples_log2;
	const char *refusal = pvr_render_refusal(desc, &samples_log2);
	struct mm_pipeline *p;
	bool made;

	if (refusal != NULL) {
		mm_set_error(MM_DRIVER ": not supported: a render pipeline with %s", refusal);
		return NULL;
	}
	if ((p = calloc(1, sizeof(*p))) == NULL) {
		mm_set_error(MM_DRIVER ": out of memory");
		return NULL;
	}
	p->device = dev;
	p->depth_format = (uint16_t)desc->depth_format;
	p->stencil_format = (uint16_t)desc->stencil_format;
	p->samples_log2 = samples_log2;
	for (unsigned i = 0; i < MM_MAX_COLORS; i++) {
		p->formats[i] = (uint16_t)desc->color_formats[i];
	}
	if ((made = pvr_render_compile(p, desc))) {
		pvr_shelf_open(&dev->shelf);
		made = pvr_render_shelve(p, desc);
		pvr_shelf_close(&dev->shelf);
		pvr_wants_take(&p->vertex_wants, &p->vertex);
		pvr_wants_take(&p->fragment_wants, &p->fragment);
		for (unsigned slot = 0; slot < p->slots; slot++) {
			p->vertex_wants.slots |= 1u << p->slot_at[slot];
		}
	}
	if (!made) {
		mm_pipeline_destroy(p);
		return NULL;
	}
	return p;
}

void
mm_pipeline_destroy(struct mm_pipeline *p)
{
	if (p != NULL) {
		pvr_shelf_drop(&p->device->shelf, &p->use);
		pvr_program_end(&p->vertex.program);
		pvr_program_end(&p->fragment.program);
		free(p);
	}
}

void
mm_pipeline_counts(const struct mm_pipeline *p, uint32_t *textures, uint32_t *samplers)
{
	*textures = pvr_program_textures(&p->fragment.program);
	*samplers = pvr_program_samplers(&p->fragment.program);
}

const struct mm_argbuf *
mm_pipeline_argbuf(const struct mm_pipeline *p, unsigned stage)
{
	return stage == 0 ? &p->vertex.facts.argbuf : &p->fragment.facts.argbuf;
}

void
mm_pipeline_vs_counts(const struct mm_pipeline *p, uint32_t *textures, uint32_t *samplers)
{
	*textures = pvr_program_textures(&p->vertex.program);
	*samplers = pvr_program_samplers(&p->vertex.program);
}
