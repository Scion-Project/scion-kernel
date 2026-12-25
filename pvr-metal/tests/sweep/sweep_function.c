/* SPDX-License-Identifier: MIT-0 */
#include "sweep.h"

#include "mesa/air_function.h"
#include "mm_log.h"
#include "mm_pass.h"
#include "pvr_compile.h"
#include "pvr_nir.h"

#include "nir.h"
#include "util/ralloc.h"

#include <stdio.h>
#include <string.h>

/* -- the state a function's interface asks for -- */

static enum pipe_format
sweep_target_format(const struct glsl_type *type)
{
	switch (nir_alu_type_get_base_type(nir_get_nir_type_for_glsl_type(type))) {
	case nir_type_int: return PIPE_FORMAT_R8G8B8A8_SINT;
	case nir_type_uint: return PIPE_FORMAT_R8G8B8A8_UINT;
	default: return PIPE_FORMAT_B8G8R8A8_UNORM;
	}
}

static void
sweep_target(struct pvr_fragment_state *state, const nir_variable *variable)
{
	const unsigned rt = (unsigned)variable->data.location - FRAG_RESULT_DATA0;
	const nir_lower_blend_channel over = { PIPE_BLEND_ADD, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_ZERO };

	if (variable->data.location >= FRAG_RESULT_DATA0 && rt < PVR_TARGETS_MOST) {
		state->target[rt].blend = (nir_lower_blend_rt){ .format = sweep_target_format(glsl_without_array(variable->type)), .rgb = over,
			.alpha = over, .colormask = 0xf };
	}
}

/* as pvr_render_targets() would have put them */
static void
sweep_targets(const nir_shader *interface, uint32_t read, struct pvr_fragment_state *state)
{
	unsigned at = 0;

	nir_foreach_variable_with_modes(variable, interface, nir_var_shader_out) {
		sweep_target(state, variable);
	}
	for (unsigned rt = 0; rt < PVR_TARGETS_MOST; rt++) {
		struct pvr_target *t = &state->target[rt];

		if ((read >> rt & 1u) != 0 && t->blend.format == PIPE_FORMAT_NONE) {
			t->blend.format = PIPE_FORMAT_B8G8R8A8_UNORM;
		}
		t->at = (uint8_t)at;
		at += pvr_storage_words(t->blend.format);
	}
}

static void
sweep_attributes(const struct air_shader_info *info, struct pvr_vertex_state *state)
{
	for (unsigned i = 0; i < info->num_vertex_attributes; i++) {
		const struct air_vertex_attribute *a = &info->vertex_attributes[i];

		if (a->index < PVR_ATTRIBUTES_MOST) {
			state->attribute[a->index] = (struct pvr_attribute){ .format = a->base_type == AIR_ATTRIB_FLOAT ? PIPE_FORMAT_R32G32B32A32_FLOAT :
			    a->base_type == AIR_ATTRIB_INT ? PIPE_FORMAT_R32G32B32A32_SINT : PIPE_FORMAT_R32G32B32A32_UINT, .buffer = 30,
			    .offset = a->index * 16u, .stride = PVR_ATTRIBUTES_MOST * 16u, .rate = 1 };
		}
	}
}

/* -- made -- */

static bool
sweep_refused(struct sweep_result *result)
{
	result->end = SWEEP_REFUSED;
	snprintf(result->why, sizeof(result->why), "%s", mm_last_error());
	return false;
}

static nir_shader *
sweep_interface(void *ctx, const struct mm_air_function *function)
{
	const struct air_to_nir_options options = { .interface_only = true, .constants = function->constants, .num_constants = function->num_constants };
	struct air_shader_info info;
	const char *wrong = NULL;

	return air_to_nir(ctx, function->bitcode, function->size, function->entry, &options, mm_air_nir_options(function->stage), &info, &wrong);
}

static bool
sweep_make(struct mm_device *device, const struct mm_air_function *function, struct pvr_compiled *out)
{
	const struct pvr_source source = { .function = function };
	struct pvr_fragment_state targets = { 0 };
	struct pvr_vertex_state attributes = { 0 };
	void *ctx;

	switch (function->stage) {
	case MESA_SHADER_COMPUTE:
		return pvr_compile_kernel(device, function, out);
	case MESA_SHADER_VERTEX:
		sweep_attributes(&function->info, &attributes);
		return pvr_compile_vertex(device, &source, &attributes, out);
	default:
		ctx = ralloc_context(NULL);
		sweep_targets(sweep_interface(ctx, function), function->info.fbfetch_targets, &targets);
		ralloc_free(ctx);
		return pvr_compile_fragment(device, &source, NULL, &targets, out);
	}
}

/* a visible function has no stage: the front end can put a kernel around it, which gives it its arguments out of a buffer */
static bool
sweep_make_visible(const struct mm_air_library *library, unsigned index, struct pvr_compiled *out)
{
	const struct air_to_nir_options options = { .library_wrapper = true };
	void *ctx = ralloc_context(NULL);
	struct air_shader_info info = { 0 };
	const char *wrong = NULL;
	nir_shader *nir = air_to_nir(ctx, library->bitcode[index], library->size[index], library->names[index], &options, &pvr_nir_options, &info, &wrong);
	bool made = nir != NULL;

	if (nir == NULL) {
		mm_set_error("%s", wrong != NULL ? wrong : "untranslatable");
	} else {
		nir->info.shared_size = info.threadgroup_bytes;
		made = pvr_nir_compile(nir, &out->program);
		if (!made) {
			mm_set_error("not supported: function %s: %s", library->names[index], out->program.wrong);
		}
	}
	ralloc_free(ctx);
	return made;
}

void
sweep_function(void *with, struct sweep_result *result)
{
	const struct sweep_function *one = with;
	const char *name = mm_air_library_name(one->library, one->index), *wrong = NULL;
	struct mm_air_function *function;
	struct pvr_compiled compiled = { 0 };
	void *ctx = ralloc_context(NULL);
	const int stage = air_module_stage(ctx, one->library->bitcode[one->index], one->library->size[one->index], NULL, &wrong);
	bool made;

	result->stage = stage == MESA_SHADER_VERTEX ? 'v' : stage == MESA_SHADER_FRAGMENT ? 'f' : stage == MESA_SHADER_COMPUTE ? 'k' : 'l';
	if (stage == MESA_SHADER_NONE) {
		made = sweep_make_visible(one->library, one->index, &compiled);
	} else {
		function = mm_air_function_new(one->library, name);
		made = function != NULL && sweep_make(one->device, function, &compiled);
	}
	if (!made) {
		sweep_refused(result);
		return;
	}
	result->end = SWEEP_MADE;
	result->words = compiled.program.count;
	result->temps = compiled.program.temps;
	result->shareds = compiled.program.shared_words;
	result->scratch = compiled.program.scratch_bytes;
}
