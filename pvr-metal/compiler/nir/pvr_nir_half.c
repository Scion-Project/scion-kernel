/* SPDX-License-Identifier: MIT-0 */
/*
 * Halves. The core calculates with floats, but takes an operand from half a register and puts a result into one on the
 * way (PVR_S0_FMT and its like, PVR_DST_FMT). So a half costs nothing, and is as coarse as the shader's author saw it on
 * Apple's GPU: iOS has loops that count in halves (-1 to 1 by a third), and with the bits in between that a half does not
 * have they go round once less.
 */
#include "pvr_nir_lower.h"
#include "pvr_nir_select.h"

#include "nir_builder.h"

/* what a half has lost stays lost: NIR's simplifications are free to give it back, unless a conversion is exact */
static bool
pvr_nir_keep_half(nir_builder *b, nir_alu_instr *alu, void *data)
{
	const nir_op_info *info = &nir_op_infos[alu->op];

	(void)b;
	(void)data;
	if (!info->is_conversion || nir_alu_type_get_base_type(info->input_types[0]) != nir_type_float || nir_src_bit_size(alu->src[0].src) != 16) {
		return false;
	}
	alu->fp_math_ctrl |= nir_fp_exact;
	return true;
}

bool
pvr_nir_keep_halves(nir_shader *nir)
{
	return nir_shader_alu_pass(nir, pvr_nir_keep_half, nir_metadata_control_flow, NULL);
}

/* the half a float is made from, if that is still there where the float is read */
const nir_alu_instr *
pvr_nir_from_half(const nir_def *def)
{
	const nir_alu_instr *alu;

	if (!nir_def_is_alu(def)) {
		return NULL;
	}
	alu = nir_def_as_alu((nir_def *)def);
	return alu->op == nir_op_f2f32 && nir_src_bit_size(alu->src[0].src) == 16 && !pvr_nir_can_change(alu->src[0].src.ssa) ? alu : NULL;
}

/* the half a float is made for: right behind it, and nobody else reads the float */
nir_alu_instr *
pvr_nir_for_half(const nir_alu_instr *alu)
{
	nir_instr *next = nir_instr_next((nir_instr *)&alu->instr);
	nir_alu_instr *half;

	if (next == NULL || next->type != nir_instr_type_alu || !list_is_singular(&alu->def.uses)) {
		return NULL;
	}
	half = nir_instr_as_alu(next);
	return (half->op == nir_op_f2f16 || half->op == nir_op_f2f16_rtne) && half->src[0].src.ssa == &alu->def ? half : NULL;
}
