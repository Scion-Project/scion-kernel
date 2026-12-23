/* SPDX-License-Identifier: MIT-0 */
#include "pvr_builtin.h"

#include "mm_log.h"

#include "held/conv.h"
#include "pvr_nir.h"

#include "nir_builder.h"
#include "util/mesa-blake3.h"

const char *
pvr_builtin_name(enum mm_builtin_shader kind)
{
	switch (kind) {
	case MM_VS_POS_UV: return "mm_vs_pos_uv";
	case MM_FS_TEXTURED: return "mm_fs_textured";
	case MM_FS_SOLID: return "mm_fs_solid";
	case MM_FS_CONVERT: return "mm_fs_convert";
	default: return "no function";
	}
}

/* -- a corner of a picture, with the place in a texture that belongs to it -- */

static nir_def *
pvr_builtin_attribute(nir_builder *b, unsigned index)
{
	return nir_load_input(b, 2, 32, nir_imm_int(b, 0), .base = (int)index, .dest_type = nir_type_float32,
	    .io_semantics.location = VERT_ATTRIB_GENERIC0 + index, .io_semantics.num_slots = 1);
}

static void
pvr_builtin_give(nir_builder *b, nir_def *value, unsigned location, unsigned base)
{
	nir_store_output(b, value, nir_imm_int(b, 0), .base = (int)base, .src_type = nir_type_float32, .io_semantics.location = location,
	    .io_semantics.num_slots = 1, .write_mask = nir_component_mask(value->num_components));
}

static void
pvr_builtin_corner(nir_builder *b)
{
	nir_def *at = pvr_builtin_attribute(b, 0);
	nir_def *place = pvr_builtin_attribute(b, 1);

	pvr_builtin_give(b, nir_vec4(b, nir_channel(b, at, 0), nir_channel(b, at, 1), nir_imm_float(b, 0), nir_imm_float(b, 1)), VARYING_SLOT_POS, 0);
	pvr_builtin_give(b, place, VARYING_SLOT_VAR0, 1);
}

/* -- colours -- */

static void
pvr_builtin_textured(nir_builder *b)
{
	nir_def *where = nir_load_barycentric(b, nir_intrinsic_load_barycentric_pixel, INTERP_MODE_SMOOTH);
	nir_def *place = nir_load_interpolated_input(b, 2, 32, where, nir_imm_int(b, 0), .base = 0, .dest_type = nir_type_float32,
	    .io_semantics.location = VARYING_SLOT_VAR0, .io_semantics.num_slots = 1);
	nir_tex_instr *tex = nir_tex_instr_create(b->shader, 1);

	tex->op = nir_texop_tex;
	tex->sampler_dim = GLSL_SAMPLER_DIM_2D;
	tex->coord_components = 2;
	tex->dest_type = nir_type_float32;
	tex->src[0] = nir_tex_src_for_ssa(nir_tex_src_coord, place);
	nir_def_init(&tex->instr, &tex->def, 4, 32);
	nir_builder_instr_insert(b, &tex->instr);
	pvr_builtin_give(b, &tex->def, FRAG_RESULT_DATA0, 0);
}

/* native-metal gives a conversion its numbers as the draw's blend colour (held/conv.h), whose bits come here as they are; and
 * asks for the pixel's place as whole numbers */
static bool
pvr_builtin_known(nir_builder *b, nir_intrinsic_instr *in, void *data)
{
	nir_def *is;

	(void)data;
	b->cursor = nir_before_instr(&in->instr);
	switch (in->intrinsic) {
	case nir_intrinsic_load_push_constant:
		is = nir_channel(b, nir_load_blend_const_color_rgba(b), nir_src_as_uint(in->src[0]) / 4);
		break;
	case nir_intrinsic_load_pixel_coord:
		is = nir_u2u16(b, nir_f2u32(b, nir_load_frag_coord_xy(b)));
		break;
	default:
		return false;
	}
	nir_def_replace(&in->def, is);
	return true;
}

struct nir_shader *
pvr_builtin_nir(const struct pvr_builtin *builtin)
{
	const mesa_shader_stage stage = builtin->kind == MM_VS_POS_UV ? MESA_SHADER_VERTEX : MESA_SHADER_FRAGMENT;
	nir_builder b;

	if (builtin->kind == MM_FS_CONVERT) {
		nir_shader *nir = mm_conv_nir(builtin->conv, &pvr_nir_options);

		if (nir != NULL) {
			nir_shader_intrinsics_pass(nir, pvr_builtin_known, nir_metadata_control_flow, NULL);
		}
		return nir;
	}
	b = nir_builder_init_simple_shader(stage, &pvr_nir_options, "%s", pvr_builtin_name(builtin->kind));
	switch (builtin->kind) {
	case MM_VS_POS_UV:
		pvr_builtin_corner(&b);
		break;
	case MM_FS_TEXTURED:
		pvr_builtin_textured(&b);
		break;
	case MM_FS_SOLID:
		pvr_builtin_give(&b, nir_imm_vec4(&b, builtin->solid[0], builtin->solid[1], builtin->solid[2], builtin->solid[3]), FRAG_RESULT_DATA0, 0);
		break;
	default:
		mm_set_error(MM_DRIVER ": there is no function %d of the driver's own", (int)builtin->kind);
		ralloc_free(b.shader);
		return NULL;
	}
	return b.shader;
}

void
pvr_builtin_hash(struct mesa_blake3 *b, const struct pvr_builtin *builtin)
{
	const uint32_t kind = builtin->kind;

	_mesa_blake3_update(b, "builtin", 7);
	_mesa_blake3_update(b, &kind, sizeof(kind));
	if (builtin->kind == MM_FS_CONVERT) {
		_mesa_blake3_update(b, builtin->conv, sizeof(*builtin->conv));  /* bytes only: no holes */
	} else if (builtin->kind == MM_FS_SOLID) {
		_mesa_blake3_update(b, builtin->solid, 4 * sizeof(float));
	}
}
