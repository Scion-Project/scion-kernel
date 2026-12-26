/* SPDX-License-Identifier: MIT-0 */
#include "pvr_compile.h"
#include "pvr_kept.h"
#include "pvr_key.h"

#include "mm_log.h"

#include "mesa/air_translate.h"
#include "pvr_nir.h"

#include "nir.h"
#include "util/ralloc.h"

#include <stdlib.h>

const struct nir_shader_compiler_options *
mm_air_nir_options(mesa_shader_stage stage)
{
	(void)stage;
	return &pvr_nir_options;
}

/* -- where a program comes from -- */

const char *
pvr_source_name(const struct pvr_source *source)
{
	return source->function != NULL ? source->function->entry : pvr_builtin_name(source->builtin.kind);
}

mesa_shader_stage
pvr_source_stage(const struct pvr_source *source)
{
	if (source->function != NULL) {
		return source->function->stage;
	}
	return source->builtin.kind == MM_VS_POS_UV ? MESA_SHADER_VERTEX : MESA_SHADER_FRAGMENT;
}

/* -- what is known of a program -- */

static unsigned
pvr_program_highest(const struct pvr_program *program, uint32_t kinds)
{
	unsigned n = 0;

	for (unsigned i = 0; i < program->n_shared; i++) {
		if ((kinds >> program->shared[i].kind & 1u) != 0) {
			n = MAX2(n, program->shared[i].index + 1);
		}
	}
	return n;
}

unsigned
pvr_program_textures(const struct pvr_program *program)
{
	return pvr_program_highest(program, 1u << PVR_SHARED_TEXTURE | 1u << PVR_SHARED_TEXTURE_SIZE | 1u << PVR_SHARED_TEXTURE_PACK);
}

unsigned
pvr_program_samplers(const struct pvr_program *program)
{
	return pvr_program_highest(program, 1u << PVR_SHARED_SAMPLER);
}

void
pvr_program_placed(struct pvr_program *program)
{
	free(program->words);
	free(program->tables);
	program->words = NULL;
	program->tables = NULL;
}

static bool
pvr_facts_take(struct pvr_facts *facts, const char *name, const struct air_shader_info *info)
{
	*facts = (struct pvr_facts){ .threadgroup_bytes = info->threadgroup_bytes, .threadgroup_arg = info->has_threadgroup_arg,
		.threadgroup_arg_base = info->threadgroup_arg_base };
	for (unsigned i = 0; i < info->num_resources; i++) {
		const struct air_resource *r = &info->resources[i];

		if (r->index >= 32) {
			continue;       /* the program says which textures it uses; what is past Metal's own is not looked at here */
		}
		switch (r->kind) {
		case AIR_RESOURCE_CONSTANT_BUFFER:
			facts->constant_buffers |= 1u << r->index;
			facts->constant_bytes[r->index] = r->size;
			break;
		case AIR_RESOURCE_DEVICE_BUFFER:
			facts->device_buffers |= 1u << r->index;
			facts->written_buffers |= (uint32_t)r->ir_write << r->index;
			break;
		case AIR_RESOURCE_IMAGE:
			facts->images |= 1u << r->index;
			facts->written_images |= (uint32_t)r->write << r->index;
			break;
		default:
			break;
		}
	}
	return mm_argbuf_take(&facts->argbuf, name, info);
}

/* The tables a draw fills have these lengths, and a shader's numbers are Metal's: one past the end is not dropped */
static bool
pvr_is_in_tables(const struct pvr_program *program, const char *name)
{
	const unsigned buffers = pvr_program_highest(program, 1u << PVR_SHARED_BUFFER | 1u << PVR_SHARED_CONSTANTS | 1u << PVR_SHARED_BUFFER_BYTES);
	const unsigned textures = pvr_program_textures(program), samplers = pvr_program_samplers(program);

	if (buffers > MM_MAX_BUFFERS || textures > MM_MAX_TEXTURES || samplers > MM_MAX_SAMPLERS) {
		mm_set_error(MM_DRIVER ": not supported: function %s: %u buffers, %u textures and %u samplers (%u, %u and %u)", name, buffers, textures,
		    samplers, MM_MAX_BUFFERS, MM_MAX_TEXTURES, MM_MAX_SAMPLERS);
	}
	return buffers <= MM_MAX_BUFFERS && textures <= MM_MAX_TEXTURES && samplers <= MM_MAX_SAMPLERS;
}

/* -- compiling -- */

/* what is left to do between NIR and a program, for each kind of function */
struct pvr_compiling {
	const struct pvr_source *source;
	const struct mm_air_function *vertex;           /* a fragment function's */
	const struct pvr_fragment_state *targets;
	const struct pvr_vertex_state *attributes;
};

static bool
pvr_compile_program(const struct pvr_compiling *c, nir_shader *nir, const struct air_shader_info *info, struct pvr_program *program)
{
	switch (pvr_source_stage(c->source)) {
	case MESA_SHADER_FRAGMENT:
		return pvr_nir_compile_fragment(nir, c->targets, program);
	case MESA_SHADER_VERTEX:
		return pvr_nir_compile_vertex(nir, c->attributes, program);
	default:
		/* Metal sizes groups when it starts them */
		nir->info.workgroup_size_variable = true;
		nir->info.shared_size = info->threadgroup_bytes;
		return pvr_nir_compile(nir, program);
	}
}

/* NULL with the error set. It goes with ctx */
static nir_shader *
pvr_compile_read(void *ctx, const struct pvr_compiling *c, struct air_shader_info *info)
{
	const struct mm_air_function *function = c->source->function;
	nir_shader *nir;

	if (function == NULL) {
		if ((nir = pvr_builtin_nir(&c->source->builtin)) != NULL) {
			ralloc_steal(ctx, nir);
		}
		return nir;
	}
	nir = mm_air_translate(ctx, function, c->source->linked, c->source->n_linked, info);
	return nir != NULL && c->vertex != NULL && !mm_air_link_inputs(nir, function, info, c->vertex) ? NULL : nir;
}

static bool
pvr_compile_run(void *ctx, const struct pvr_compiling *c, struct pvr_compiled *out)
{
	struct air_shader_info info = { 0 };
	nir_shader *nir = pvr_compile_read(ctx, c, &info);

	if (nir == NULL) {
		return false;
	}
	if (!pvr_compile_program(c, nir, &info, &out->program)) {
		mm_set_error(MM_DRIVER ": not supported: function %s: %s", pvr_source_name(c->source),
		    out->program.wrong != NULL ? out->program.wrong : "the compiler gave no program");
		pvr_program_end(&out->program);
		return false;
	}
	if ((c->source->function != NULL && !pvr_is_in_tables(&out->program, pvr_source_name(c->source))) ||
	    !pvr_facts_take(&out->facts, pvr_source_name(c->source), &info)) {
		pvr_program_end(&out->program);
		return false;
	}
	return true;
}

static bool
pvr_compile_do(struct mm_device *dev, const blake3_hash key, const struct pvr_compiling *c, struct pvr_compiled *out)
{
	void *ctx;
	bool made;

	memset(out, 0, sizeof(*out));
	if (pvr_kept_load(dev, key, out)) {
		return true;
	}
	if (mm_shader_cache_only_miss(pvr_source_name(c->source))) {
		return false;
	}
	ctx = ralloc_context(NULL);
	made = pvr_compile_run(ctx, c, out);
	ralloc_free(ctx);
	if (made) {
		__atomic_fetch_add(&dev->compiles, 1, __ATOMIC_RELAXED);
		pvr_kept_store(dev, key, out);
	}
	return made;
}

static bool
pvr_is_stage(const struct pvr_source *source, mesa_shader_stage stage, const char *what)
{
	const bool is = pvr_source_stage(source) == stage;

	if (!is) {
		mm_set_error(MM_DRIVER ": %s is no %s function", pvr_source_name(source), what);
	}
	return is;
}

bool
pvr_compile_kernel(struct mm_device *dev, const struct mm_air_function *function, struct pvr_compiled *out)
{
	const struct pvr_source source = { .function = function };
	blake3_hash key;

	if (!pvr_is_stage(&source, MESA_SHADER_COMPUTE, "kernel")) {
		return false;
	}
	pvr_key_kernel(key, function);
	return pvr_compile_do(dev, key, &(struct pvr_compiling){ .source = &source }, out);
}

bool
pvr_compile_fragment(struct mm_device *dev, const struct pvr_source *source, const struct mm_air_function *vertex,
    const struct pvr_fragment_state *state, struct pvr_compiled *out)
{
	blake3_hash key;

	if (!pvr_is_stage(source, MESA_SHADER_FRAGMENT, "fragment")) {
		return false;
	}
	pvr_key_fragment(key, source, vertex, state);
	return pvr_compile_do(dev, key, &(struct pvr_compiling){ .source = source, .vertex = vertex, .targets = state }, out);
}

bool
pvr_compile_vertex(struct mm_device *dev, const struct pvr_source *source, const struct pvr_vertex_state *state, struct pvr_compiled *out)
{
	blake3_hash key;

	if (!pvr_is_stage(source, MESA_SHADER_VERTEX, "vertex")) {
		return false;
	}
	pvr_key_vertex(key, source, state);
	return pvr_compile_do(dev, key, &(struct pvr_compiling){ .source = source, .attributes = state }, out);
}
