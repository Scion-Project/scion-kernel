/* SPDX-License-Identifier: MIT-0 */
/*
 * What numbers become where NIR leaves it open and Apple's GPU does not. Measured there with small kernels of our own:
 *
 * a float that does not fit into a byte or a half stops at the most (or least) it holds, as it does with a word, and what is no
 * number is 0. NIR's f2u8(300.0) is anything, and the core keeps the low bits: a colour a little over 1 would come out black.
 *
 * pow of a number below 0 is what mathematics says where the exponent is whole, pow(-3, 3) = -27, and no number elsewhere. By
 * logarithms alone it never is a number, and iOS squares differences with pow(x, 2).
 */
#include "pvr_nir_lower.h"

#include "nir_builder.h"

static nir_def *
pvr_numbers_all(nir_builder *b, const nir_def *like, uint32_t value)
{
	return nir_replicate(b, nir_imm_int(b, (int32_t)value), like->num_components);
}

/* the core's own conversion to a word stops where it should */
static nir_def *
pvr_numbers_stop(nir_builder *b, nir_def *x, unsigned bits, bool is_signed)
{
	nir_def *whole;

	if (!is_signed) {
		whole = nir_f2u32(b, x);
		return nir_u2uN(b, nir_umin(b, whole, pvr_numbers_all(b, whole, u_uintN_max(bits))), bits);
	}
	whole = nir_f2i32(b, x);
	whole = nir_imin(b, whole, pvr_numbers_all(b, whole, (uint32_t)u_intN_max(bits)));
	return nir_i2iN(b, nir_imax(b, whole, pvr_numbers_all(b, whole, (uint32_t)u_intN_min(bits))), bits);
}

static nir_def *
pvr_numbers_pow(nir_builder *b, nir_def *x, nir_def *y)
{
	nir_def *whole = nir_feq(b, nir_ffloor(b, y), y), *odd = nir_feq_imm(b, nir_ffract(b, nir_fmul_imm(b, y, 0.5)), 0.5), *power;

	power = nir_fpow(b, nir_bcsel(b, whole, nir_fabs(b, x), x), y);
	return nir_bcsel(b, nir_iand(b, odd, nir_flt_imm(b, x, 0)), nir_fneg(b, power), power);
}

static bool
pvr_numbers_one(nir_builder *b, nir_alu_instr *alu, void *data)
{
	nir_def *is;

	(void)data;
	b->cursor = nir_before_instr(&alu->instr);
	b->fp_math_ctrl = alu->fp_math_ctrl;
	switch (alu->op) {
	case nir_op_f2i8:
	case nir_op_f2i16:
		is = pvr_numbers_stop(b, nir_ssa_for_alu_src(b, alu, 0), alu->def.bit_size, true);
		break;
	case nir_op_f2u8:
	case nir_op_f2u16:
		is = pvr_numbers_stop(b, nir_ssa_for_alu_src(b, alu, 0), alu->def.bit_size, false);
		break;
	case nir_op_fpow:
		is = pvr_numbers_pow(b, nir_ssa_for_alu_src(b, alu, 0), nir_ssa_for_alu_src(b, alu, 1));
		break;
	default:
		return false;
	}
	nir_def_replace(&alu->def, is);
	return true;
}

bool
pvr_nir_lower_numbers(nir_shader *nir)
{
	return nir_shader_alu_pass(nir, pvr_numbers_one, nir_metadata_control_flow, NULL);
}
