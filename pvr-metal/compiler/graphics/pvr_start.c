/* SPDX-License-Identifier: MIT-0 */
#include "pvr_start.h"

#include "pvr_nir.h"

#include "nir_builder.h"
#include "util/format/u_format.h"

static enum glsl_base_type
pvr_start_type(enum pipe_format format)
{
	return util_format_is_pure_uint(format) ? GLSL_TYPE_UINT : util_format_is_pure_sint(format) ? GLSL_TYPE_INT : GLSL_TYPE_FLOAT;
}

static nir_def *
pvr_start_color(nir_builder *b, unsigned rt)
{
	return nir_load_ubo(b, 4, 32, nir_imm_int(b, PVR_START_COLORS), nir_imm_int(b, (int)rt * 16), .align_mul = 16, .align_offset = 0,
	    .range_base = 0, .range = ~0);
}

/* the texel that is where the pixel is, or its sample with the number of the pixel's */
static nir_def *
pvr_start_texel(nir_builder *b, unsigned rt, enum glsl_base_type type, bool many)
{
	nir_tex_instr *tex = nir_tex_instr_create(b->shader, 2);

	tex->op = many ? nir_texop_txf_ms : nir_texop_txf;
	tex->sampler_dim = many ? GLSL_SAMPLER_DIM_MS : GLSL_SAMPLER_DIM_2D;
	tex->coord_components = 2;
	tex->dest_type = nir_get_nir_type_for_glsl_base_type(type) | 32;
	tex->texture_index = rt;
	tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, nir_f2i32(b, nir_load_frag_coord_xy(b)));
	tex->src[1] = many ? nir_tex_src_for_ssa(nir_tex_src_ms_index, nir_load_sample_id(b)) :
	    nir_tex_src_for_ssa(nir_tex_src_lod, nir_imm_int(b, 0));
	nir_def_init(&tex->instr, &tex->def, 4, 32);
	nir_builder_instr_insert(b, &tex->instr);
	return &tex->def;
}

bool
pvr_start_compile(const struct pvr_start_state *state, struct pvr_program *program)
{
	const nir_lower_blend_channel over = { PIPE_BLEND_ADD, PIPE_BLENDFACTOR_ONE, PIPE_BLENDFACTOR_ZERO };
	nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, &pvr_nir_options, "the start of a tile");
	struct pvr_fragment_state fragment = { .samples_log2 = state->samples_log2 };
	const bool many = state->samples_log2 != 0;
	bool gives = false, good;

	for (unsigned rt = 0; rt < PVR_TARGETS_MOST; rt++) {
		const enum pipe_format format = state->target[rt].format;
		const enum glsl_base_type type = pvr_start_type(format);
		nir_variable *out;

		if (format == PIPE_FORMAT_NONE || state->target[rt].begins == PVR_BEGINS_ANYHOW) {
			continue;
		}
		fragment.target[rt] = (struct pvr_target){ .blend = { .format = format, .rgb = over, .alpha = over, .colormask = 0xf },
			.at = state->target[rt].at };
		out = nir_variable_create(b.shader, nir_var_shader_out, glsl_vector_type(type, 4), "color");
		out->data.location = FRAG_RESULT_DATA0 + (int)rt;
		nir_store_var(&b, out, state->target[rt].begins == PVR_BEGINS_COLOR ? pvr_start_color(&b, rt) : pvr_start_texel(&b, rt, type, many),
		    0xf);
		gives = true;
	}
	*program = (struct pvr_program){ .wrong = "a start of a tile that gives nothing" };
	good = gives && pvr_nir_compile_fragment(b.shader, &fragment, program);
	ralloc_free(b.shader);
	return good;
}
