/* SPDX-License-Identifier: MIT-0 */
/*
 * Conversions the converter has no way to: it takes and gives words (PVR_FLOAT_TO_S32 and its like), and a half is made from
 * a float, or a float from a half, by a move with a format. What is between the two takes both.
 */
#include "pvr_nir_lower.h"

#include "nir_builder.h"

/* a conversion between floats, or between whole numbers, is one instruction of its own */
static bool
pvr_nir_crosses(nir_alu_type from, nir_alu_type to)
{
	return (nir_alu_type_get_base_type(from) == nir_type_float) != (nir_alu_type_get_base_type(to) == nir_type_float);
}

static bool
pvr_nir_convert(nir_builder *b, nir_alu_instr *alu, void *data)
{
	const nir_op_info *info = &nir_op_infos[alu->op];
	const nir_alu_type to = info->output_type;
	nir_alu_type from = info->input_types[0];
	const unsigned bits = alu->def.bit_size, from_bits = nir_src_bit_size(alu->src[0].src);
	const bool half_in = nir_alu_type_get_base_type(from) == nir_type_float && from_bits == 16;
	nir_def *is;

	(void)data;
	if (!info->is_conversion || !pvr_nir_crosses(from, to) || (!half_in && bits == 32) || bits == 64 || from_bits == 64) {
		return false;
	}
	b->cursor = nir_before_instr(&alu->instr);
	is = nir_ssa_for_alu_src(b, alu, 0);
	if (half_in) {
		is = nir_f2f32(b, is);
	}
	from = (nir_alu_type)(nir_alu_type_get_base_type(from) | is->bit_size);
	is = nir_type_convert(b, is, from, (nir_alu_type)(nir_alu_type_get_base_type(to) | 32), nir_rounding_mode_undef);
	nir_def_replace(&alu->def, nir_convert_to_bit_size(b, is, nir_alu_type_get_base_type(to), bits));
	return true;
}

bool
pvr_nir_lower_convert(nir_shader *nir)
{
	return nir_shader_alu_pass(nir, pvr_nir_convert, nir_metadata_control_flow, NULL);
}
